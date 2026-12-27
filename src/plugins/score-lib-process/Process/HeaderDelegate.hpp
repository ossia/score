#pragma once
#include <Process/FullViewIcon.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <ossia/detail/small_vector.hpp>

#include <memory>
#include <optional>

namespace Dataflow
{
class PortItem;
}
namespace Process
{
class NodeStateItem;
class SCORE_LIB_PROCESS_EXPORT HeaderDelegate
    : public QObject
    , public Process::GraphicsShapeItem
{
public:
  HeaderDelegate(const Process::ProcessModel& m, const Process::Context& doc)
      : m_model{m}
      , m_context{doc}
  {
  }

  ~HeaderDelegate() override;

  virtual void updateText() = 0;
  //! The header is above the process shown alone in the main view
  virtual void setFullView() { }

  const Process::ProcessModel& model() const noexcept { return m_model; }

  const Process::ProcessModel& m_model;
  const Process::Context& m_context;
};

class SCORE_LIB_PROCESS_EXPORT DefaultHeaderDelegate : public Process::HeaderDelegate
{
public:
  DefaultHeaderDelegate(const Process::ProcessModel& m, const Process::Context& doc);
  ~DefaultHeaderDelegate() override;

  void updateText() override;
  void setFullView() override;
  const QPen&
  textPen(Process::Style&, const Process::ProcessModel& model) const noexcept;

  void updateBench(double d);
  void setSize(QSizeF sz) final override;
  void on_zoomRatioChanged(ZoomRatio) final override { updateText(); }

protected:
  void updatePorts();
  //! After the others; `layout()` puts it in its place
  void addButton(QGraphicsItem& button);
  //! The buttons which have room beside the name, the inlets, then the name
  void layout();
  //! While it is pointed at
  [[nodiscard]] std::optional<TitleLine> title() const;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  QPixmap m_line, m_bench;
  NodeStateItem* m_state{};
  ossia::small_vector<QGraphicsItem*, 4> m_buttons;
  ossia::small_vector<Dataflow::PortItem*, 3> m_inPorts;
  std::unique_ptr<FullViewIcon> m_open;
  TitleZone* m_title{};
  std::size_t m_leaveAt{};
  double m_portEndX{};
  //! Between the buttons and the inlets
  double m_portGap{};
  bool m_sel{};

  QString m_lastText;
  const QPen* m_lastPen{};
};

class SCORE_LIB_PROCESS_EXPORT FooterDelegate
    : public QObject
    , public QGraphicsItem
{
public:
  FooterDelegate(const Process::ProcessModel& m, const Process::Context& doc);

  ~FooterDelegate() override;

  virtual void setSize(QSizeF sz) = 0;
  QRectF boundingRect() const final override;

  const Process::ProcessModel& model() const noexcept { return m_model; }

protected:
  const Process::ProcessModel& m_model;
  const Process::Context& m_context;
  QSizeF m_size{};

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

  int type() const override;
};

class SCORE_LIB_PROCESS_EXPORT DefaultFooterDelegate : public Process::FooterDelegate
{
public:
  DefaultFooterDelegate(const Process::ProcessModel& m, const Process::Context& doc);
  ~DefaultFooterDelegate() override;

  void setSize(QSizeF sz) final override;

protected:
  void updatePorts();
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  ossia::small_vector<Dataflow::PortItem*, 3> m_outPorts;
  double m_portEndX{};
};

SCORE_LIB_PROCESS_EXPORT
QPixmap makeGlyphs(const QString& glyph, const QPen& pen);
}
