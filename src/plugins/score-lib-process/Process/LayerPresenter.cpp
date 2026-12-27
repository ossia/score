// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "LayerPresenter.hpp"

#include "LayerView.hpp"

#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <QPointer>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Process::LayerPresenter)
W_OBJECT_IMPL(FocusDispatcher)
namespace Process
{
Context::Context(
    const score::DocumentContext& doc, DataflowManager& dfm, FocusDispatcher& d)
    : score::DocumentContext{doc}
    , dataflow{dfm}
    , focusDispatcher{d}
    , processList{doc.app.interfaces<Process::LayerFactoryList>()}
{
}

LayerPresenter::~LayerPresenter() = default;

LayerPresenter::LayerPresenter(
    const ProcessModel& model, const LayerView* view, const Context& ctx,
    QObject* parent)
    : QObject{parent}
    , m_context{ctx, *this}
    , m_process{model}
{
  connect(view, &LayerView::presetDropReceived, this, &LayerPresenter::handlePresetDrop);

  // The view of a presenter is its own, made for it
  const_cast<LayerView*>(view)->takesFileDrop
      = [self = QPointer{this}](const QMimeData& mime) {
    return self
           && FileDropOnProcess::viewTakes(
               self->m_process, mime, self->m_context.context.app);
  };
  connect(view, &LayerView::fileDropReceived, this, &LayerPresenter::handleFileDrop);

  connect(
      view, &Process::LayerView::pressed, this, &Process::LayerPresenter::requestFocus);

  connect(
      view, &Process::LayerView::askContextMenu, this,
      &Process::LayerPresenter::requestContextMenu);
}

void LayerPresenter::requestContextMenu(const QPoint& pos, const QPointF& scenePos)
{
  if(m_focus)
  {
    contextMenuRequested(pos, scenePos);
    return;
  }

  m_context.context.focusDispatcher.focus(this);
  QMetaObject::invokeMethod(
      this,
      [this, pos, scenePos] {
    deselectOthers();
    contextMenuRequested(pos, scenePos);
      },
      Qt::QueuedConnection);
}

void LayerPresenter::deselectOthers()
{
  const auto isIn = [](const QObject* object, const QObject* parent) {
    while(object && object != parent)
      object = object->parent();
    return object != nullptr;
  };

  auto& stack = m_context.context.selectionStack;
  Selection others;
  for(const auto& object : stack.currentSelection())
    if(object && !isIn(object, &m_process) && !isIn(&m_process, object))
      others.append(object);
  if(!others.empty())
    stack.deselectObjects(others);
}

void LayerPresenter::handlePresetDrop(const QPointF&, const QMimeData& mime)
{
  auto data = mime.data(score::mime::processpreset());
  auto& procs = m_context.context.app.interfaces<Process::ProcessFactoryList>();
  auto& load_preset_ifaces
      = this->m_context.context.app.interfaces<LoadPresetCommandFactoryList>();
  if(load_preset_ifaces.empty())
    return;
  if(auto preset = Process::Preset::fromJson(procs, data))
  {
    // TODO effect
    if(preset->key.key == m_process.concreteKey())
    {
      auto cmd = load_preset_ifaces.make(
          &LoadPresetCommandFactory::make, m_process, *preset, m_context.context);
      if(cmd)
        CommandDispatcher<>{m_context.context.commandStack}.submit(cmd);
    }
  }
}

void LayerPresenter::handleFileDrop(const QMimeData& mime)
{
  const QString file = singleDroppedFile(mime);
  if(file.isEmpty())
    return;
  const auto& ctx = m_context.context;
  FileDropOnProcess::resolve(m_process, file, ctx.app)
      .applyLater(m_process, file, ctx, this);
}

void LayerPresenter::requestFocus()
{
  if(this->m_process.flags() & Process::ProcessFlags::ItemRequiresUniqueFocus)
    m_context.context.focusDispatcher.focus(this);
}

void LayerPresenter::takeEditActions(LayerView& view)
{
  view.setEditor(this);
  view.setFlag(QGraphicsItem::ItemIsFocusable, true);
  // A node opens the layer menu itself: with the focus there would be two
  const bool inNode = qobject_cast<NodeItem*>(parent());
  connect(&view, &LayerView::pressed, this, [this, &view, inNode](QPointF pos) {
    if(!inNode)
      m_context.context.focusDispatcher.focus(this);
    // Not added to the others with Ctrl
    score::SelectionDispatcher{m_context.context.selectionStack}.select(
        Selection{const_cast<ProcessModel*>(&selectedAt(pos))});
    // Last: a node that is selected takes it
    view.setFocus(Qt::MouseFocusReason);
  });
}

const ProcessModel& LayerPresenter::selectedAt(QPointF) const
{
  return m_process;
}

bool LayerPresenter::focused() const
{
  return m_focus;
}

void LayerPresenter::setFocus(bool focus)
{
  m_focus = focus;
  on_focusChanged();
}

void LayerPresenter::on_focusChanged() { }

void LayerPresenter::setFullView() { }
void LayerPresenter::setAlone() { }

std::optional<std::pair<double, double>>
LayerPresenter::takeRow(const TimeVal&, const TimeVal&) const
{
  return {};
}

double LayerPresenter::minimumAloneHeight() const
{
  return 0.;
}

void LayerPresenter::setContentFirst(bool b) noexcept
{
  m_contentFirst = b;
}

bool LayerPresenter::takesMouse(QPointF) const
{
  return true;
}

bool LayerPresenter::copy()
{
  return false;
}

bool LayerPresenter::cut()
{
  return false;
}

bool LayerPresenter::paste()
{
  return false;
}

bool LayerPresenter::remove()
{
  return false;
}

bool LayerPresenter::edits(const QObject& selected) const
{
  for(const QObject* o = &selected; o; o = o->parent())
    if(o == &m_process)
      return true;
  return false;
}

bool LayerPresenter::selectAll()
{
  return false;
}

bool LayerPresenter::deselectAll()
{
  return false;
}

const ProcessModel& LayerPresenter::model() const noexcept
{
  return m_process;
}

void LayerPresenter::fillContextMenu(
    QMenu&, QPoint pos, QPointF scenepos, const LayerContextMenuManager&)
{
}

GraphicsShapeItem* LayerPresenter::makeSlotHeaderDelegate()
{
  return nullptr;
}

GraphicsShapeItem::~GraphicsShapeItem() { }

void GraphicsShapeItem::setSize(QSizeF sz)
{
  prepareGeometryChange();
  m_sz = sz;
  update();
}

QRectF GraphicsShapeItem::boundingRect() const
{
  return {0, 0, m_sz.width(), m_sz.height()};
}
}
