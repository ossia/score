#pragma once
#include <Curve/Palette/CurveEditionSettings.hpp>
#include <Curve/Point/CurvePointModel.hpp>
#include <Curve/Point/CurvePointView.hpp>
#include <Curve/Segment/CurveSegmentModel.hpp>
#include <Curve/Segment/CurveSegmentView.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/model/IdentifiedObjectMap.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <QObject>
#include <QPoint>
#include <QRect>

#include <functional>
#include <optional>

#include <score_plugin_curve_export.h>

#include <verdigris>

class QActionGroup;
class QMenu;
namespace Curve
{
class SegmentList;
struct Style;
class View;
class Model;

class SCORE_PLUGIN_CURVE_EXPORT Presenter final : public QObject
{
  friend class View;
  W_OBJECT(Presenter)
public:
  Presenter(
      const score::DocumentContext& lst, const Curve::Style&, const Model&, View*,
      QObject* parent);
  virtual ~Presenter();

  const score::DocumentContext& context() const noexcept
  {
    return m_commandDispatcher.stack().context();
  }

  const auto& points() const noexcept { return m_points; }
  const auto& segments() const noexcept { return m_segments; }

  // Removes all the points & segments
  void clear();

  const Model& model() const noexcept { return m_model; }
  View& view() const noexcept { return *m_view; }

  void setRect(const QRectF& rect);

  void enableActions(bool);

  // Changes the colors
  void enable();
  void disable();
  //! Being edited (its layer has the focus): the views of its points and
  //! segments are made for a curve of many points too
  void setEdited(bool);

  Curve::EditionSettings& editionSettings() noexcept { return m_editionSettings; }

  void fillContextMenu(QMenu&, const QPoint&, const QPointF&);

  void removeSelection();

  //! Replaces the selected point arrays, or all of them if none is selected, by
  //! linear segments that follow them within the simplification tolerance.
  void convertSamplesToPoints();

  //! What is selected is taken from further than the others, then the nearest
  //! point. What would be taken lights up.
  void setPicksNearest(bool);
  bool picksNearest() const noexcept { return m_picksNearest; }
  //! The point or the segment which is taken there
  [[nodiscard]] QGraphicsItem* pick(QPointF scenePos) const;
  //! No position: the mouse is not over the curve
  void light(std::optional<QPointF> scenePos);
  //! The tool of a press made now: where the nearest is picked, a curve that
  //! never had the focus is edited from the first press.
  [[nodiscard]] Curve::Tool tool() const noexcept;

  // Used to allow moving outside [0; 1] when in the panel view.
  bool boundedMove() const noexcept { return m_boundedMove; }
  void setBoundedMove(bool b) noexcept { m_boundedMove = b; }

  QRectF rect() const noexcept { return m_localRect; }

  //! Where a point dragged to `x` lands, e.g. following the timeline's
  //! magnetism for processes whose x is time. Identity when unset.
  void setMagnetism(std::function<double(double)> f) noexcept
  {
    m_magnetism = std::move(f);
  }
  double magnetic(double x) const { return m_magnetism ? m_magnetism(x) : x; }

public:
  void contextMenuRequested(const QPoint& arg_1, const QPointF& arg_2)
      E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, contextMenuRequested, arg_1, arg_2)

private:
  // Context menu actions
  //! What the menu opened at `scenePos` acts on: the selection when it holds
  //! what is there, else what is there
  void selectForMenu(const QPointF& scenePos);
  void updateSegmentsType(const UuidKey<Curve::SegmentFactory>& segment);

  // Setup utilities
  void setPos(PointView&);
  void setPos(SegmentView&);
  void setupSignals();
  void setupView();
  void setupStateMachine();

  // Adding
  void addPoint(PointView*);
  void addSegment(SegmentView*);

  void addPoint_impl(PointView*);
  void addSegment_impl(SegmentView*);

  void setupPointConnections(PointView*);
  void setupSegmentConnections(SegmentView*);
  void modelReset();
  //! Whether the points and segments have views now, see updateViews
  bool wantsViews() const noexcept;
  //! Views of the points and segments for a curve that is edited or small,
  //! else the curve drawn by its view alone
  void updateViews();

  const SegmentList& m_curveSegments;
  QRectF m_localRect;
  std::function<double(double)> m_magnetism;

  const Model& m_model;
  graphics_item_ptr<View> m_view;

  IdContainer<PointView, PointModel> m_points;
  IdContainer<SegmentView, SegmentModel> m_segments;

  // Required dispatchers
  CommandDispatcher<> m_commandDispatcher;

  const Curve::Style& m_style;
  Curve::EditionSettings& m_editionSettings;

  QMenu* m_contextMenu{};

  bool m_enabled = true;
  bool m_edited = false;
  bool m_boundedMove = true;
  bool m_picksNearest = false;
  std::optional<QPointF> m_mouse;
};
}
