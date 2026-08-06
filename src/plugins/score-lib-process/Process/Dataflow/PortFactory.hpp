#pragma once
#include <Process/Dataflow/Port.hpp>

#include <score/graphics/WidgetPresentation.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/serialization/VisitorCommon.hpp>

#include <optional>
class QGraphicsItem;
namespace Inspector
{
class Layout;
}
namespace Dataflow
{
class PortItem;
}
namespace Process
{
struct Context;
//! Overrides of a control's default presentation in a layout
struct ControlPresentation
{
  //! Widget override, where the port supports it
  enum class Widget
  {
    Default,
    Knob,  //!< float sliders
    Combo, //!< enumerations
    None   //!< the port and its label only, for any control
  };

  //! Display only: the port name is unchanged
  std::optional<QString> label;
  bool labelVisible{true};
  score::ControlSize size{score::ControlSize::Normal};
  bool valueOnHover{false};
  Widget widget{Widget::Default};
  //! Where the label and the value sit across the control: Qt::AlignLeft at
  //! its left edge, else as its widget places them. From the layout the
  //! control is in, e.g. a grid aligned left.
  Qt::Alignment alignment{};

  bool isDefault() const noexcept
  {
    return !label && labelVisible && size == score::ControlSize::Normal
           && !valueOnHover && widget == Widget::Default;
  }
};

struct ControlLayout
{
  QGraphicsItem* container{};
  Dataflow::PortItem* port_item{};
  QGraphicsItem* control{};
  score::SimpleTextItem* label{};
  //   QRectF itemRect;
};

class SCORE_LIB_PROCESS_EXPORT PortFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(Process::Port, "4d461658-5c27-4a12-ba97-3d9392561ece")
public:
  ~PortFactory() override;

  virtual Process::Port* load(const VisitorVariant&, QObject* parent) = 0;

  // Just the port
  virtual Dataflow::PortItem* makePortItem(
      Process::Inlet& port, const Process::Context& ctx, QGraphicsItem* parent,
      QObject* context);
  virtual Dataflow::PortItem* makePortItem(
      Process::Outlet& port, const Process::Context& ctx, QGraphicsItem* parent,
      QObject* context);

  // Just the control
  virtual QGraphicsItem* makeControlItem(
      Process::ControlInlet& port, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context);
  virtual QGraphicsItem* makeControlItem(
      Process::ControlOutlet& port, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context);

  // Port + control + text
  ControlLayout makeFullItem(
      Process::ControlInlet& port, const Process::Context& ctx, QGraphicsItem* parent,
      QObject* context, const ControlPresentation& presentation = {});
  ControlLayout makeFullItem(
      Process::ControlOutlet& port, const Process::Context& ctx, QGraphicsItem* parent,
      QObject* context, const ControlPresentation& presentation = {});

  //! Reapply native geometry after resizing a control or moving it into this assembly.
  //! The port item and label must still belong to the supplied document port.
  void layoutFullItem(
      ControlLayout& item, const Process::Port& port,
      const ControlPresentation& presentation = {}) const;

  // Port + text
  ControlLayout makeLabelItem(
      Process::Inlet& port, const Process::Context& ctx, QGraphicsItem* parent,
      QObject* context);
  ControlLayout makeLabelItem(
      Process::Outlet& port, const Process::Context& ctx, QGraphicsItem* parent,
      QObject* context);

  // Widget stuff
  virtual void setupInletInspector(
      const Process::Inlet& port, const score::DocumentContext& ctx, QWidget* parent,
      Inspector::Layout& lay, QObject* context);
  virtual void setupOutletInspector(
      const Process::Outlet& port, const score::DocumentContext& ctx, QWidget* parent,
      Inspector::Layout& lay, QObject* context);

  virtual PortItemLayout defaultLayout() const noexcept;
};

class SCORE_LIB_PROCESS_EXPORT PortFactoryList final
    : public score::InterfaceList<PortFactory>
{
public:
  using object_type = Process::Port;
  ~PortFactoryList();
  Process::Port* loadMissing(
      const UuidKey<Process::Port>& key, const VisitorVariant& vis,
      QObject* parent) const;
};

template <typename Model_T>
class PortFactory_T final : public Process::PortFactory
{
public:
  ~PortFactory_T() override = default;

private:
  UuidKey<Process::Port> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Model_T>::get();
  }

  Model_T* load(const VisitorVariant& vis, QObject* parent) override
  {
    return score::deserialize_dyn(vis, [&](auto&& deserializer) {
      return new Model_T{deserializer, parent};
    });
  }
};

SCORE_LIB_PROCESS_EXPORT
void readPorts(
    DataStreamReader& wr, const Process::Inlets& ins, const Process::Outlets& outs);

SCORE_LIB_PROCESS_EXPORT
void readPorts(
    JSONReader& obj, const Process::Inlets& ins, const Process::Outlets& outs);

//! What a saved port with no factory loads as: the generic port of its
//! direction, or a stand-in that writes back its key and data verbatim.
enum class UnknownPorts
{
  Generic,
  Opaque
};

SCORE_LIB_PROCESS_EXPORT
void writePorts(
    DataStreamWriter& wr, const Process::PortFactoryList& pl, Process::Inlets& ins,
    Process::Outlets& outs, QObject* parent,
    UnknownPorts unknown = UnknownPorts::Generic);

SCORE_LIB_PROCESS_EXPORT
void writePorts(
    const JSONWriter& obj, const Process::PortFactoryList& pl, Process::Inlets& ins,
    Process::Outlets& outs, QObject* parent,
    UnknownPorts unknown = UnknownPorts::Generic);
}
