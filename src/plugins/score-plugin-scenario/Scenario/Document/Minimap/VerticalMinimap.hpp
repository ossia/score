#pragma once
#include <QColor>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPointer>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <optional>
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
 * timeline up and down. The main interval is a line at the top, at the height
 * it has in the timeline, and its slots fill the strip below.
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
  //! Shown with the timeline, whatever the interval has
  void setActive(bool);
  //! Where the timeline's scene has the main interval, and its colour
  void setInterval(double sceneY, const QColor& color);
  //! What the processes show changed: drawn again
  void refresh();

  //! The interval and its slots, and the part shown, in the timeline's scene
  QRectF contentRect() const;
  QRectF visibleRect() const;
  //! Strip pixels per pixel of the timeline's scene, vertically
  double verticalScale() const;
  //! A height of the timeline's scene in the strip
  double toStrip(double sceneY) const;
  //! Where the frame of the visible part is, in the strip
  QRectF frameRect() const;

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

  //! The colour of the slots, a little apart from the space around them
  static QColor bandColor();

private:
  //! Where the main interval is in the strip
  double top() const;
  void layoutContent();
  //! What dragging goes through, from one end of the scroll bar to the other:
  //! the height of the frame when nothing cuts it, and the way left for it
  struct Travel
  {
    double frame{};
    double length{};
  };
  Travel travel() const;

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
  double m_intervalY{};
  //! Where the frame was grabbed, from its place along the travel, while dragging
  std::optional<double> m_grab;
  QColor m_intervalColor;
};
}
