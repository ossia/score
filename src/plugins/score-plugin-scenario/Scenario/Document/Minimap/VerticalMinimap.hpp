#pragma once
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPointer>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <vector>

namespace Process
{
class MiniLayer;
class ProcessModel;
}

namespace Scenario
{
/**
 * Beside the timeline, in place of its vertical scroll bar: the whole score
 * from top to bottom, as in a code editor's minimap. Each slot of the shown
 * interval is a band at its height; a process that draws a mini layer (a
 * scenario draws its intervals and their boxes) draws it in its band, across
 * the whole duration. The part the timeline shows is a frame: dragging it,
 * clicking elsewhere or turning the wheel over the strip scrolls the
 * timeline up and down. While the timeline shows every slot whole, there is
 * nothing to scroll to and the strip hides.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT VerticalMinimap final : public QGraphicsView
{
public:
  //! A slot of the timeline, in the timeline's scene coordinates
  struct Band
  {
    double top{};
    double height{};
    bool operator==(const Band&) const = default;
    //! The process whose mini layer is drawn in the band, if it has one
    const Process::ProcessModel* process{};
  };
  using LayerMaker
      = std::function<Process::MiniLayer*(const Process::ProcessModel&)>;

  VerticalMinimap(QGraphicsView& timeline, LayerMaker makeLayer, QWidget* parent = nullptr);
  ~VerticalMinimap() override;

  /**
   * What the timeline holds: its slots, the duration the strip spans across,
   * and the duration of the interval they belong to, in the unit TimeVal::impl
   * uses. Mini layers are kept for the processes still shown and made for the
   * new ones; the others are drawn as Process::paintSchematic does. Nothing
   * is drawn again if all of this is as it was.
   */
  void setContent(std::vector<Band> bands, double durationImpl, double intervalImpl);
  void clear();
  //! Whether the timeline is there to scroll. The strip then shows by itself
  //! when the slots do not all fit in the view.
  void setActive(bool);
  //! What the processes show changed: drawn again
  void refresh();

  //! The timeline's whole height and the part of it shown, in its scene
  QRectF contentRect() const;
  QRectF visibleRect() const;
  //! Strip pixels per pixel of the timeline's scene, vertically
  double verticalScale() const;
  //! Where the frame of the visible part is, in the strip
  QRectF frameRect() const;

  QSize sizeHint() const override;

  //! The colour of the slots, a little apart from the space around them
  static QColor bandColor();

private:
  bool slotsFit() const;
  void updateShown();
  void layoutContent();
  void scrollTimelineTo(double sceneTop);

  void resizeEvent(QResizeEvent*) override;
  void drawBackground(QPainter*, const QRectF&) override;
  void drawForeground(QPainter*, const QRectF&) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;

  //! What draws a band's process: its mini layer, or nothing for the
  //! processes sketched in the background
  struct Layer
  {
    const Process::ProcessModel* process{};
    Process::MiniLayer* item{};
    QMetaObject::Connection destroyed;
  };

  QGraphicsScene m_scene;
  QPointer<QGraphicsView> m_timeline;
  LayerMaker m_makeLayer;
  std::vector<Band> m_bands;
  std::vector<Layer> m_layers;
  double m_durationImpl{};
  double m_intervalImpl{};
  //! Where the frame was grabbed, from its top, while dragging
  double m_grab{-1.};
  bool m_active{true};
};
}
