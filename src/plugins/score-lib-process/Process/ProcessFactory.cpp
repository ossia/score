// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ProcessFactory.hpp"

#include <Process/HeaderDelegate.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Schematic.hpp>

#include <score/model/path/PathSerialization.hpp>

#include <QPainter>
#include <QTextOption>
#include <QTimer>

#include <wobjectimpl.h>
namespace Process
{
ProcessModelFactory::~ProcessModelFactory() { }

Descriptor ProcessModelFactory::descriptor(const ProcessModel& m) const noexcept
{
  return descriptor(m.effect());
}

LayerFactory::~LayerFactory() { }

std::optional<double> LayerFactory::recommendedHeight() const noexcept
{
  return std::nullopt;
}

ProcessFactoryList::~ProcessFactoryList() { }

LayerFactoryList::~LayerFactoryList() { }

class DefaultLayerView final : public LayerView
{
public:
  DefaultLayerView(QGraphicsItem* parent)
      : LayerView(parent)
  {
  }
  void paint_impl(QPainter* p) const override
  {
    QTextOption o;
    o.setAlignment(Qt::AlignCenter);
    p->setPen(Qt::white);
    p->drawText(boundingRect(), m_txt, o);
  }
  QString m_txt;
};

class DefaultLayerPresenter final : public LayerPresenter
{
  Process::LayerView* m_view{};

public:
  DefaultLayerPresenter(
      const Process::ProcessModel& model, Process::LayerView* v, const Context& ctx,
      QObject* parent)
      : LayerPresenter{model, v, ctx, parent}
      , m_view{v}
  {
    auto vi = dynamic_cast<DefaultLayerView*>(v);
    vi->m_txt = model.metadata().getName();
    connect(&model.metadata(), &score::ModelMetadata::NameChanged, this, [=](auto t) {
      vi->m_txt = t;
      vi->update();
    });
  }

  ~DefaultLayerPresenter() override { }

  void setWidth(qreal width, qreal defaultWidth) override { m_view->setWidth(width); }
  void setHeight(qreal height) override { m_view->setHeight(height); }

  void putToFront() override { m_view->setVisible(true); }
  void putBehind() override { m_view->setVisible(false); }

  void on_zoomRatioChanged(ZoomRatio) override { }
  void parentGeometryChanged() override { }
};
LayerPresenter* LayerFactory::makeLayerPresenter(
    const ProcessModel& m, LayerView* v, const Context& context, QObject* parent) const
{
  return new DefaultLayerPresenter{m, v, context, parent};
}

LayerView* LayerFactory::makeLayerView(
    const ProcessModel& view, const Process::Context& context,
    QGraphicsItem* parent) const
{
  return new DefaultLayerView{parent};
}

Process::MiniLayer*
LayerFactory::makeMiniLayer(const ProcessModel& view, QGraphicsItem* parent) const
{
  return nullptr;
}

score::ResizeableItem* LayerFactory::makeItem(
    const ProcessModel&, const Process::Context& ctx, QGraphicsItem* parent) const
{
  return nullptr;
}

bool LayerFactory::hasCodeEditor(
    const ProcessModel&, const score::DocumentContext& ctx) const noexcept
{
  return false;
}
QWidget* LayerFactory::makeCodeEditor(
    const ProcessModel&, const score::DocumentContext& ctx, QWidget* parent) const
{
  return nullptr;
}

QWidget* LayerFactory::makeScriptUI(
    ProcessModel&, const score::DocumentContext& ctx, QWidget* parent) const
{
  return nullptr;
}

bool LayerFactory::hasFullView(const ProcessModel& proc) const noexcept
{
  // What unfolds in time has a timeline worth the whole view, and a host has
  // its children's nodes. An effect has its controls, which its node already
  // shows whole, and often no layer at all.
  return proc.asHost() || !(proc.flags() & ProcessFlags::TimeIndependent);
}

bool LayerFactory::fullViewIsTemporal(const ProcessModel& proc) const noexcept
{
  // An effect has no time of its own to show.
  return !(proc.flags() & ProcessFlags::TimeIndependent);
}

LayerView* LayerFactory::makeFullView(
    const ProcessModel& proc, const Process::Context& context,
    QGraphicsItem* parent) const
{
  return makeLayerView(proc, context, parent);
}

LayerPresenter* LayerFactory::makeFullViewPresenter(
    const ProcessModel& proc, LayerView* view, const Process::Context& context,
    QObject* parent) const
{
  return makeLayerPresenter(proc, view, context, parent);
}

LayerFactory::FullViewWidgets LayerFactory::makeFullViewWidgets(
    ProcessModel&, const Process::Context&, LayerPresenter&) const
{
  return {};
}

namespace
{
std::function<void(const ProcessModel&)>& fullViewHandler()
{
  static std::function<void(const ProcessModel&)> f;
  return f;
}
}

bool LayerFactory::dropOnNode(
    const Process::ProcessModel&, const QMimeData&, const score::DocumentContext&) const
{
  return false;
}

void showFullView(const ProcessModel& proc)
{
  // Queued: the request often comes from an item of the view it replaces,
  // from inside that item's own event handler.
  QTimer::singleShot(0, const_cast<ProcessModel*>(&proc), [p = &proc] {
    if(auto& f = fullViewHandler())
      f(*p);
  });
}

void setFullViewHandler(std::function<void(const ProcessModel&)> handler)
{
  fullViewHandler() = std::move(handler);
}

bool LayerFactory::hasExternalUI(
    const ProcessModel&, const score::DocumentContext& ctx) const noexcept
{
  return false;
}
QWidget* LayerFactory::makeExternalUI(
    ProcessModel&, const score::DocumentContext& ctx, QWidget* parent) const
{
  return nullptr;
}

HeaderDelegate* LayerFactory::makeHeaderDelegate(
    const ProcessModel& model, const Process::Context& ctx, QGraphicsItem* parent) const
{
  return new DefaultHeaderDelegate{model, ctx};
}
FooterDelegate* LayerFactory::makeFooterDelegate(
    const ProcessModel& model, const Process::Context& ctx) const
{
  return new DefaultFooterDelegate{model, ctx};
}

bool LayerFactory::matches(const ProcessModel& p) const
{
  return matches(p.concreteKey());
}

bool LayerFactory::matches(const UuidKey<Process::ProcessModel>& p) const
{
  return false;
}

ProcessFactoryList::object_type* ProcessFactoryList::loadMissing(
    const VisitorVariant& vis, const score::DocumentContext& ctx, QObject* parent) const
{
  SCORE_TODO;
  return nullptr;
}

void LayerFactory::paintSchematic(
    QPainter& p, const Process::ProcessModel& proc, const QRectF& rect,
    const TimeVal&) const
{
  paintSchematicBlock(p, proc, rect);
}

QColor LayerFactory::schematicColor(const Process::ProcessModel& proc) const
{
  return outputColor(proc);
}

LayerFactory* LayerFactoryList::findDefaultFactory(const ProcessModel& proc) const
{
  return findDefaultFactory(proc.concreteKey());
}

LayerFactory*
LayerFactoryList::findDefaultFactory(const UuidKey<ProcessModel>& proc) const
{
  for(auto& fac : *this)
  {
    if(fac.matches(proc))
      return &fac;
  }
  return nullptr;
}

void ProcessModelFactory::begin(
    const ProcessModel&, const std::function<void(score::Command*)>&) const
{
}

QString ProcessModelFactory::customConstructionData() const noexcept
{
  return {};
}
}
