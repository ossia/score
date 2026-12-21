#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Nodal/CommandFactory.hpp>
#include <Nodal/Commands.hpp>
#include <Nodal/Presenter.hpp>
#include <Nodal/Process.hpp>
#include <Nodal/View.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/selection/Selection.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QPointer>
#include <QTimer>

namespace Nodal
{

Presenter::Presenter(
    const Model& layer, View* view, const Process::Context& ctx, QObject* parent)
    : Process::LayerPresenter{layer, view, ctx, parent}
    , m_model{layer}
    , m_view{view}
{
  bind(layer.nodes, *this);

  connect(view, &View::dropReceived, this, &Presenter::on_drop);
  connect(view, &View::areaSelectRequested, this, &Presenter::on_areaSelect);
  connect(view, &View::doubleClicked, this, &Presenter::openProcessPicker);

  if(auto itv = Scenario::closestParentInterval(m_model.parent()))
  {
    auto& dur = itv->duration;
    con(ctx.execTimer, &QTimer::timeout, this, [&] {
      {
        float p = ossia::max((float)dur.playPercentage(), 0.f);
        for(Process::NodeItem& node : m_nodes)
        {
          node.setPlayPercentage(p, dur.defaultDuration());
        }
      }
    });

    auto reset_exec = [this] {
      for(Process::NodeItem& node : m_nodes)
      {
        node.setPlayPercentage(0.f, TimeVal{});
      }
    };
    connect(&m_model, &Model::stopExecution, this, reset_exec);
    connect(&m_model, &Model::resetExecution, this, reset_exec);
  }
}

Presenter::~Presenter()
{
  m_nodes.remove_all();
}

void Presenter::setWidth(qreal val, qreal defaultWidth)
{
  m_view->setWidth(val);
  m_defaultW = defaultWidth;

  const auto d = m_model.duration();
  for(Process::NodeItem& node : m_nodes)
  {
    node.setParentDuration(d);
  }
}

void Presenter::setHeight(qreal val)
{
  m_view->setHeight(val);
}

void Presenter::putToFront()
{
  m_view->setOpacity(1);
}

void Presenter::putBehind()
{
  m_view->setOpacity(0.2);
}

void Presenter::on_zoomRatioChanged(ZoomRatio ratio)
{
  m_ratio = ratio;
  const auto d = m_model.duration();
  for(Process::NodeItem& node : m_nodes)
  {
    node.setParentDuration(d);
  }
}

void Presenter::parentGeometryChanged() { }

void Presenter::on_drop(const QPointF& pos, const QMimeData& mime)
{
  const auto& ctx = context().context;
  auto& layer = m_model;
  if(mime.hasFormat(score::mime::processdata()))
  {
    Mime<Process::ProcessData>::Deserializer des{mime};
    Process::ProcessData p = des.deserialize();

    auto cmd = new CreateNode(layer, pos, p.key, p.customData, getStrongId(layer.nodes));
    CommandDispatcher<> d{ctx.commandStack};
    d.submit(cmd);
  }
  else
  {
    // TODO refactor with EffectProcessLayer
    const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();

    if(auto res = handlers.getDrop(mime, ctx, Process::dropChooserMenu(ctx)); !res.empty())
    {
      RedoMacroCommandDispatcher<DropNodesMacro> cmd{ctx.commandStack};
      score::Dispatcher_T disp{cmd};
      for(const auto& proc : res)
      {
        auto& p = proc.creation;
        // TODO fudge pos a bit
        auto create
            = new CreateNode(layer, pos, p.key, p.customData, getStrongId(layer.nodes));
        cmd.submit(create);
        if(auto fx = layer.nodes.find(create->nodeId()); fx != layer.nodes.end())
        {
          if(proc.setup)
          {
            proc.setup(*fx, disp);
          }
        }
      }

      cmd.commit();
    }
  }
}

void Presenter::openProcessPicker(QPointF pos)
{
  // The document may be closed before a process is picked.
  QPointer<Presenter> self = this;
  Scenario::pickProcess(
      context().context.app, Process::ProcessFlags::SupportsTemporal,
      [self, pos](const Library::PickedProcess& p) {
    if(!self)
      return;
    const auto& ctx = self->context().context;
    auto& layer = self->m_model;
    RedoMacroCommandDispatcher<DropNodesMacro> cmd{ctx.commandStack};
    auto create = new CreateNode(
        layer, pos, p.preset ? p.preset->key.key : p.key,
        p.preset ? p.preset->key.effect : p.customData, getStrongId(layer.nodes));
    cmd.submit(create);
    const auto id = create->nodeId();
    if(p.preset)
      if(auto node = layer.nodes.find(id); node != layer.nodes.end())
        if(auto load = ctx.app.interfaces<Process::LoadPresetCommandFactoryList>().make(
               &Process::LoadPresetCommandFactory::make, *node, *p.preset, ctx))
          cmd.submit(load);
    cmd.commit();
    // Looked up again: loading a preset may have remade the node
    if(auto node = layer.nodes.find(id); node != layer.nodes.end())
      ctx.selectionStack.pushNewSelection({&*node});
  });
}

void Presenter::on_created(Process::ProcessModel& n)
{
  auto item = new Process::NodeItem{n, m_context.context, m_model.duration(), m_view};
  item->setPos(n.position());
  m_nodes.insert(item);
}

void Presenter::on_removing(const Process::ProcessModel& n)
{
  m_nodes.erase(n.id());
}

void Presenter::on_areaSelect(QRectF rect, bool cumulation)
{
  Selection sel;
  for(Process::NodeItem& node : m_nodes)
  {
    const QRectF nodeRect = m_view->mapRectFromScene(node.sceneBoundingRect());
    if(rect.intersects(nodeRect))
      sel.append(node.model());
  }
  sel = filterSelections(sel, m_context.context.selectionStack.currentSelection(), cumulation);
  score::SelectionDispatcher{m_context.context.selectionStack}.select(sel);
}
}
