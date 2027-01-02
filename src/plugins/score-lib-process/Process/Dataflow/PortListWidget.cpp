#include <Device/ItemModels/NodeBasedItemModel.hpp>
#include <Device/Widgets/DeviceModelProvider.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/AddressAccessorEditWidget.hpp>
#include <Process/Dataflow/ControlClipboard.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Process.hpp>

#include <Inspector/InspectorLayout.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>

#include <score/model/Skin.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/ArrowButton.hpp>
#include <score/widgets/FormRows.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SetIcons.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/PortAddressComboBox.hpp>
#include <Process/Dataflow/PortType.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/Commands/ReorderCables.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Execution/SourcesWatch.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <score/model/ModelMetadata.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <QCheckBox>
#include <QIcon>
#include <QPointer>
#include <QTimer>
#include <QSignalBlocker>
#include <QComboBox>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QStyleOptionButton>
#include <QToolButton>

#include <cmath>
#include <functional>
#include <utility>
#include <State/ValueConversion.hpp>
#include <core/application/ApplicationSettings.hpp>
#include <QCursor>
#include <QLabel>
#include <QGridLayout>
#include <QStyleOptionComboBox>
#include <QWheelEvent>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>
#include <algorithm>
namespace Process
{
namespace
{
QString portTypeName(PortType type)
{
  switch(type)
  {
    case PortType::Audio:
      return QObject::tr("Audio port");
    case PortType::Midi:
      return QObject::tr("MIDI port");
    case PortType::Texture:
      return QObject::tr("Texture port");
    case PortType::Geometry:
      return QObject::tr("Geometry port");
    case PortType::Message:
    default:
      return QObject::tr("Value port");
  }
}

/**
 * @brief The port of a row, which opens its details.
 *
 * A ring in the colour of its type, as the ports of the nodes; filled when it
 * has an address, with a line on its left when it has a cable and an arrow up
 * when it goes to the parent interval.
 */
class PortButton final : public score::ArrowButton
{
public:
  PortButton(const Process::Port& port, QWidget* parent)
      : score::ArrowButton{Qt::RightArrow, parent}
      , m_port{&port}
  {
    setObjectName(QStringLiteral("PortDrawerButton"));
    connect(&port, &Port::nameChanged, this, &PortButton::describe);
    connect(&port, &Port::exposedChanged, this, &PortButton::describe);
    connect(&port, &Port::cablesChanged, this, &PortButton::describe);
    connect(&port, &Port::addressChanged, this, &PortButton::describe);
    if(auto outlet = qobject_cast<const Outlet*>(&port))
      connect(outlet, &Outlet::propagateChanged, this, &PortButton::describe);
    describe();
  }

  QSize sizeHint() const override
  {
    const int s = score::scaledPixels(22);
    return {s, s};
  }

private:
  bool propagated() const
  {
    auto outlet = qobject_cast<const Outlet*>(m_port.data());
    return outlet && outlet->propagate();
  }

  void describe()
  {
    if(!m_port)
      return;
    QStringList state{portTypeName(m_port->type())};
    if(m_port->address().isSet())
      state.push_back(tr("has an address"));
    if(!m_port->cables().empty())
      state.push_back(tr("has a cable"));
    if(propagated())
      state.push_back(tr("propagated"));
    const QString text = state.join(QStringLiteral(", "));
    score::setHelp(
        this, text,
        tr("Port settings\nShow or hide the address, the cables and the other "
           "settings of this port."));
    setAccessibleName(displayName(*m_port) + QStringLiteral(": ") + text);
    update();
  }

  void paintEvent(QPaintEvent*) override
  {
    if(!m_port)
      return;
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing);

    const bool open = arrowType() == Qt::DownArrow;
    if(open || underMouse() || hasFocus())
    {
      QColor back = palette().color(QPalette::Highlight);
      back.setAlphaF(open ? 0.35 : 0.18);
      p.setPen(Qt::NoPen);
      p.setBrush(back);
      p.drawRoundedRect(rect(), 3, 3);
    }
    if(hasFocus())
    {
      p.setPen(palette().color(QPalette::Highlight));
      p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    }

    const double u = width() / 22.;
    const QPointF c{width() / 2., height() / 2.};
    const double r = 4. * u;
    QPen pen{portBrush(m_port->type()).color(), 1.7 * u};
    p.setPen(pen);
    p.setBrush(
        m_port->address().isSet() ? QBrush{pen.color()} : QBrush{Qt::NoBrush});
    p.drawEllipse(c, r, r);
    if(!m_port->cables().empty())
      p.drawLine(QPointF{0., c.y()}, QPointF{c.x() - r, c.y()});
    if(propagated())
    {
      const double x = width() - 3. * u;
      pen.setWidthF(1.3 * u);
      p.setPen(pen);
      p.drawLine(QPointF{x, c.y() + 4. * u}, QPointF{x, c.y() - 4. * u});
      p.setBrush(Qt::NoBrush);
      p.drawPolyline(
          QPolygonF{{QPointF{x - 2.2 * u, c.y() - 1.6 * u}, QPointF{x, c.y() - 4. * u},
                     QPointF{x + 2.2 * u, c.y() - 1.6 * u}}});
    }
  }

  QPointer<const Process::Port> m_port;
};
}

//! What the rows of a port are made from and can change without a signal, as when
//! it is loaded again
struct PortListWidget::Shown
{
  State::AddressAccessor address;
  std::vector<Path<Process::Cable>> cables;
  State::Domain domain;
  double gain{};
  Process::pan_weight pan;

  explicit Shown(const Port& port)
      : address{port.address()}
      , cables{port.cables()}
  {
    if(auto control = qobject_cast<const ControlInlet*>(&port))
      domain = control->domain();
    else if(auto control = qobject_cast<const ControlOutlet*>(&port))
      domain = control->domain();
    else if(auto audio = qobject_cast<const AudioOutlet*>(&port))
    {
      gain = audio->gain();
      pan = audio->pan();
    }
  }
  bool operator==(const Shown&) const = default;
};

struct PortListWidget::PortRows
{
  //! Null once it is deleted, even if another one is where it was
  QPointer<const Port> port;
  Shown shown;
  QPointer<QToolButton> remove;
};

PortListWidget::PortListWidget(
    const Process::ProcessModel& proc, const score::DocumentContext& ctx,
    QWidget* parent)
    : QWidget{parent}
    , m_process{proc}
    , m_ctx{ctx}
    , m_lists{List{.name = "PortListInputs"}, List{.name = "PortListOutputs"}}
{
  auto lay = new Inspector::VBoxLayout{this};
  lay->setSpacing(0);
  reload();

  con(proc, &Process::ProcessModel::controlAdded, this, &PortListWidget::reload);
  con(proc, &Process::ProcessModel::controlRemoved, this, &PortListWidget::reload);
  con(proc, &Process::ProcessModel::controlOutletAdded, this, &PortListWidget::reload);
  con(proc, &Process::ProcessModel::controlOutletRemoved, this, &PortListWidget::reload);
  con(proc, &Process::ProcessModel::inletsChanged, this, &PortListWidget::reload);
  con(proc, &Process::ProcessModel::outletsChanged, this, &PortListWidget::reload);
}

PortListWidget::~PortListWidget() = default;

void PortListWidget::reload()
{
  // Some processes change both and only tell one: a list whose ports are the same
  // is not touched
  const auto host = m_process.asHost();
  const auto listed = [&](const auto& all) {
    std::vector<const Port*> ports;
    ports.reserve(all.size());
    for(const Port* port : all)
      if(!host || host->usesOwnPorts() || host->innerPort(*port))
        ports.push_back(port);
    return ports;
  };
  update(m_lists[0], true, !m_process.inlets().empty(), listed(m_process.inlets()));
  update(m_lists[1], false, !m_process.outlets().empty(), listed(m_process.outlets()));
}

void PortListWidget::update(
    List& list, bool input, bool any, const std::vector<const Port*>& ports)
{
  const auto user_ports = m_process.userPorts();
  const bool add = user_ports && !user_ports->newPorts(input).empty();
  if(!add && !any)
  {
    if(list.section)
      list.expanded = list.section->isExpanded();
    delete std::exchange(list.section, nullptr);
    list.rows.clear();
    list.form.reset();
    return;
  }

  if(!list.section)
  {
    // What was folded stays folded
    list.section = new Inspector::Section{input ? tr("Inputs") : tr("Outputs"), this};
    list.section->setObjectName(QLatin1String{list.name});
    list.section->content()->setObjectName(
        QLatin1String{list.name} + QStringLiteral("Rows"));
    list.section->setExpanded(list.expanded);
    list.form.emplace(list.section->rows(), *list.section->header());
    static_cast<QBoxLayout*>(layout())->insertWidget(input ? 0 : -1, list.section);
    if(const auto outputs = m_lists[1].section; input && outputs)
      setTabOrder(outputs->header()->previousInFocusChain(), list.section->header());
  }
  if(add && !list.add)
  {
    list.add = makeAddButton(input);
    list.section->addHeaderWidget(list.add);
  }
  else if(!add)
  {
    delete list.add;
  }

  ossia::hash_map<const Port*, int> places;
  places.reserve(list.rows.size());
  for(int k = 0; k < std::ssize(list.rows); k++)
  {
    // One that is not there anymore can be where a new one is
    const auto& r = list.rows[k];
    if(r.port && bool(r.remove) == (user_ports && user_ports->contains(*r.port))
       && r.shown == Shown{*r.port})
      places.emplace(r.port.data(), k);
  }
  std::vector<int> from;
  from.reserve(ports.size());
  std::vector<PortRows> rows;
  rows.reserve(ports.size());
  for(auto port : ports)
  {
    const auto it = places.find(port);
    from.push_back(it != places.end() ? it->second : -1);
    if(it != places.end())
      rows.push_back(std::move(list.rows[it->second]));
    else
      rows.push_back({.port = port, .shown = Shown{*port}});
  }
  list.rows = std::move(rows);

  auto& form = list.section->rows();
  list.form->arrange(from, [&](int i) {
    auto& row = list.rows[i];
    const Port& port = *ports[i];
    const int first = form.rowCount();
    PortWidgetSetup::setupInInspector(port, m_ctx, form, list.section->form());
    if(user_ports && user_ports->contains(port))
      form.addRow(QString{}, makeUserPortEditor(port, row.remove));
    if(first < form.rowCount())
      for(auto role : {QFormLayout::LabelRole, QFormLayout::FieldRole})
        if(auto item = form.itemAt(first, role); item && item->widget())
          return follow(list, port, *item->widget());
  });
  if(list.add)
    setTabOrder(list.section->header(), list.add);
  // It can be that nothing keeps them anymore
  for(auto& row : list.rows)
    if(row.remove)
      showWhyKept(*row.remove, *row.port);
}

void PortListWidget::follow(List& list, const Port& port, QWidget& rows)
{
  // All rows follow these by themselves, but not always a new domain
  const auto changed = [&list, &port] {
    const auto it
        = ossia::find_if(list.rows, [&](const auto& r) { return r.port == &port; });
    if(it != list.rows.end())
      it->shown = Shown{port};
  };
  connect(&port, &Port::cablesChanged, &rows, changed);
  connect(&port, &Port::addressChanged, &rows, changed);
  if(auto audio = qobject_cast<const AudioOutlet*>(&port))
  {
    connect(audio, &AudioOutlet::gainChanged, &rows, changed);
    connect(audio, &AudioOutlet::panChanged, &rows, changed);
  }
}

void PortListWidget::showWhyKept(QToolButton& remove, const Port& port) const
{
  const auto kept = m_process.userPorts()->whyKept(port);
  remove.setEnabled(kept.isEmpty());
  score::setHelp(&remove, kept.isEmpty() ? tr("Remove the port") : kept);
}

QToolButton* PortListWidget::makeAddButton(bool input)
{
  auto button = new QToolButton{this};
  button->setObjectName(
      input ? QStringLiteral("AddInput") : QStringLiteral("AddOutput"));
  button->setText(QStringLiteral("+"));
  Process::showAsAdd(*button);
  button->setAutoRaise(true);
  button->setPopupMode(QToolButton::InstantPopup);
  score::setHelp(button, input ? tr("Add an input") : tr("Add an output"));

  auto menu = new QMenu{button};
  const auto fill = [this, menu, input] {
    menu->clear();
    // Queued: the list is made again by the command.
    for(auto& port : m_process.userPorts()->newPorts(input))
      connect(
          menu->addAction(port.text), &QAction::triggered, this,
          [this, make = std::move(port.make)] {
        if(auto cmd = make())
          CommandDispatcher<>{m_ctx.commandStack}.submit(cmd);
      }, Qt::QueuedConnection);
  };
  fill();
  connect(menu, &QMenu::aboutToShow, this, fill);
  button->setMenu(menu);
  return button;
}

QWidget*
PortListWidget::makeUserPortEditor(const Port& port, QPointer<QToolButton>& remove)
{
  auto row = new QWidget{this};
  auto hl = new score::MarginLess<QHBoxLayout>{row};
  hl->setSpacing(4);

  const QPointer<const Port> p{&port};
  auto name = new QLineEdit{port.name(), row};
  name->setObjectName(QStringLiteral("PortName"));
  score::setHelp(name, tr("Name of the port"));
  connect(&port, &Port::nameChanged, name, &QLineEdit::setText);
  connect(name, &QLineEdit::editingFinished, this, [this, name, p] {
    if(p && !name->text().isEmpty() && name->text() != p->name())
      if(auto cmd = m_process.userPorts()->makeRename(*p, name->text()))
        CommandDispatcher<>{m_ctx.commandStack}.submit(cmd);
  });
  hl->addWidget(name, 1);

  remove = new QToolButton{row};
  remove->setObjectName(QStringLiteral("RemovePort"));
  remove->setText(QStringLiteral("\u2212"));
  remove->setAutoRaise(true);
  connect(
      remove, &QToolButton::clicked, this,
      [this, p] {
    if(p)
      if(auto cmd = m_process.userPorts()->makeRemove(*p))
        CommandDispatcher<>{m_ctx.commandStack}.submit(cmd);
  }, Qt::QueuedConnection);
  hl->addWidget(remove);
  return row;
}

AddressStatus
AddressStatus::of(const Process::Port& port, const score::DocumentContext& ctx)
{
  AddressStatus st;
  if(!port.address().isSet())
    return st;

  const auto in = qobject_cast<const Inlet*>(&port);
  if(in && in->addressUse() == AddressUse::Off)
  {
    st.kind = Unused;
    st.reason = QObject::tr("The address is turned off, in the From list");
    return st;
  }
  if(in && (in->addressUse() == AddressUse::On || in->sceneFollow()))
    return st;

  // Graphics nodes pull their textures and geometries from the address and
  // push them to it whatever the cables (Gfx::gfx_exec_node::run)
  switch(port.type())
  {
    case PortType::Texture:
    case PortType::Geometry:
      return st;
    default:
      break;
  }

  int glutton = 0;
  int other = 0;
  for(const auto& path : port.cables())
  {
    if(auto cable = path.try_find(ctx); cable && cable->enabled())
    {
      if(cable->type() == CableType::ImmediateGlutton)
        glutton++;
      else
        other++;
    }
  }

  const bool inlet = in != nullptr;
  bool propagated = false;
  if(auto outlet = qobject_cast<const Outlet*>(&port);
     outlet && (port.type() == PortType::Audio || port.type() == PortType::Midi))
    // There is nothing to propagate to above the top interval
    propagated = isPropagated(*outlet) && parentProcess(&port);

  if(glutton == 0 && other == 0 && !propagated)
    return st;

  if(glutton > 0)
  {
    // The engine copies the address for each immediate glutton cable whose
    // other end is not running this tick (graph_util::init_inlet,
    // graph_util::teardown_outlet)
    st.kind = WhileCablesIdle;
    st.reason = inlet ? QObject::tr("The address is read while the cables are idle")
                      : QObject::tr("The address is written while the cables are idle");
    return st;
  }

  st.kind = Unused;
  if(inlet)
  {
    st.reason
        = QObject::tr("The address is not read: the cables are strict or delayed");
  }
  else if(other == 0)
  {
    st.reason = QObject::tr("The address is not written while Propagate is checked");
  }
  else
  {
    st.reason
        = propagated
              ? QObject::tr(
                    "The address is not written: the cables are strict or delayed "
                    "and Propagate is checked")
              : QObject::tr(
                    "The address is not written: the cables are strict or delayed");
  }
  return st;
}

static void
showInspectorMenu(const Port& port, const score::DocumentContext& ctx, QPoint global)
{
  QMenu menu;
  if(qobject_cast<const ControlInlet*>(&port) || qobject_cast<const ControlOutlet*>(&port))
    addControlValueActions(menu, port, ctx);
  for(auto& fac : ctx.app.interfaces<PortContextMenuFactoryList>())
    fac.setupInspectorMenu(menu, port, ctx);
  if(!menu.actions().empty())
    menu.exec(global);
}

static QString shownValue(const ControlInlet& inlet, const ossia::value& v)
{
  if(auto box = qobject_cast<const ComboBox*>(&inlet))
    if(auto it = ossia::find_if(
           box->alternatives, [&](const auto& a) { return a.second == v; });
       it != box->alternatives.end())
      return it->first;
  return State::convert::toPrettyString(v);
}

namespace
{
//! The closest parent of a port that has a name: a process, an interval
const IdentifiedObjectAbstract* namedOwner(const QObject* port)
{
  for(auto obj = port ? port->parent() : nullptr; obj; obj = obj->parent())
  {
    if(obj->findChild<const score::ModelMetadata*>(
           QString{}, Qt::FindDirectChildrenOnly))
      return qobject_cast<const IdentifiedObjectAbstract*>(obj);
  }
  return nullptr;
}

const score::ModelMetadata* metadataOf(const QObject& obj)
{
  return obj.findChild<const score::ModelMetadata*>(
      QString{}, Qt::FindDirectChildrenOnly);
}

QString ownerName(const IdentifiedObjectAbstract& obj)
{
  if(auto md = metadataOf(obj))
    return md->getName();
  return obj.objectName();
}

QString cableTypeName(CableType t)
{
  switch(t)
  {
    case CableType::ImmediateStrict:
      return QObject::tr("strict");
    case CableType::DelayedGlutton:
      return QObject::tr("delayed");
    case CableType::DelayedStrict:
      return QObject::tr("delayed, strict");
    case CableType::ImmediateGlutton:
    default:
      return {};
  }
}

//! Selection changes rebuild the inspector, which owns the widget that asks
//! for it: the selection is made once the click has been handled.
void selectLater(
    const score::DocumentContext& ctx, QPointer<const IdentifiedObjectAbstract> obj)
{
  QTimer::singleShot(0, &ctx.selectionStack, [&ctx, obj] {
    if(obj)
      score::SelectionDispatcher{ctx.selectionStack}.select(*obj);
  });
}

/**
 * @brief Base for the widgets that follow the cables of a port.
 *
 * Every change (a cable added or removed, its type, the name of what is at
 * the other end) schedules one refresh once the event loop is back, as these
 * signals come in the middle of commands that are still editing the model.
 */
class PortCableWatcher : public QWidget
{
public:
  PortCableWatcher(
      const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent)
      : QWidget{parent}
      , m_port{&port}
      , m_ctx{ctx}
  {
    connect(&port, &Port::cablesChanged, this, &PortCableWatcher::schedule);
    connect(&port, &Port::cableSwitched, this, &PortCableWatcher::schedule);
    connect(&port, &Port::addressChanged, this, &PortCableWatcher::schedule);
    if(auto outlet = qobject_cast<const Outlet*>(&port))
      connect(outlet, &Outlet::propagateChanged, this, &PortCableWatcher::schedule);
    if(auto inlet = qobject_cast<const Inlet*>(&port))
    {
      connect(inlet, &Inlet::addressUseChanged, this, &PortCableWatcher::schedule);
      connect(inlet, &Inlet::sceneFollowChanged, this, &PortCableWatcher::schedule);
    }
  }

  void schedule()
  {
    if(m_pending)
      return;
    m_pending = true;
    QTimer::singleShot(0, this, [this] {
      m_pending = false;
      refresh();
    });
  }

  void refresh()
  {
    delete m_watch;
    m_watch = new QObject{this};
    if(m_port)
      rebuild(*m_port);
  }

protected:
  virtual void rebuild(const Process::Port& port) = 0;

  //! The cables of the port, watched until the next refresh
  template <typename F>
  void forEachCable(const Process::Port& port, F&& f)
  {
    const auto inlet = qobject_cast<const Inlet*>(&port);
    std::vector<Cable*> cables;
    if(inlet)
    {
      // The top one first
      cables = orderedCables(*inlet, m_ctx);
      std::reverse(cables.begin(), cables.end());
    }
    else
    {
      for(const auto& path : port.cables())
        if(auto cable = path.try_find(m_ctx))
          cables.push_back(cable);
    }
    for(auto cable : cables)
    {
      connect(cable, &Cable::typeChanged, m_watch, [this] { schedule(); });
      connect(cable, &Cable::orderChanged, m_watch, [this] { schedule(); });
      connect(cable, &Cable::enabledChanged, m_watch, [this] { schedule(); });

      const Port* other = inlet
                              ? static_cast<const Port*>(cable->source().try_find(m_ctx))
                              : static_cast<const Port*>(cable->sink().try_find(m_ctx));
      if(other)
      {
        connect(other, &Port::nameChanged, m_watch, [this] { schedule(); });
        connect(other, &Port::exposedChanged, m_watch, [this] { schedule(); });
        if(auto owner = namedOwner(other))
          if(auto md = metadataOf(*owner))
            connect(md, &score::ModelMetadata::NameChanged, m_watch, [this] {
              schedule();
            });
      }
      f(*cable, other);
    }
  }

  QPointer<const Process::Port> m_port;
  const score::DocumentContext& m_ctx;
  QObject* m_watch{};
  bool m_pending{};
};

QString countText(int values)
{
  return values == 1 ? QObject::tr("1 value") : QObject::tr("%1 values").arg(values);
}

//! What the row of a cable shows of its other end
struct CableEnd
{
  const IdentifiedObjectAbstract* target{};
  QString text;
  QString rich;
};

CableEnd cableEnd(const Cable& cable, const Port& other)
{
  CableEnd res;
  const auto owner = namedOwner(&other);
  // A port inside another one, such as the gain of an output, is not in the
  // panel of the process
  res.target = other.parent() == owner ? owner : &other;
  if(owner)
  {
    const auto name = ownerName(*owner);
    res.text = name + QStringLiteral(": ");
    res.rich
        = QStringLiteral("<a href=\"owner\">%1</a>: ").arg(name.toHtmlEscaped());
  }
  QString port = displayName(other);
  if(auto t = cableTypeName(cable.type()); !t.isEmpty())
    port += QStringLiteral(" (%1)").arg(t);
  res.text += port;
  res.rich += port.toHtmlEscaped();
  return res;
}

QToolButton*
makeSelectButton(const Cable& cable, const score::DocumentContext& ctx, QWidget* parent)
{
  auto sel = new QToolButton{parent};
  sel->setObjectName(QStringLiteral("SelectCable"));
  sel->setIcon(makeIcons(
      QStringLiteral(":/icons/show_cables_on.png"),
      QStringLiteral(":/icons/show_cables_hover.png"),
      QStringLiteral(":/icons/show_cables_off.png"),
      QStringLiteral(":/icons/show_cables_disabled.png")));
  sel->setIconSize(QSize{16, 16});
  sel->setAutoRaise(true);
  score::setHelp(sel, QObject::tr("Select the cable"));
  QObject::connect(
      sel, &QToolButton::clicked, sel,
      [&ctx, c = QPointer<const IdentifiedObjectAbstract>{&cable}] {
    selectLater(ctx, c);
  });
  return sel;
}

//! The width of the panel is never decided by a name.
void takeWidthLeft(QWidget& text)
{
  auto policy = text.sizePolicy();
  policy.setHorizontalPolicy(QSizePolicy::Ignored);
  text.setSizePolicy(policy);
  text.setMinimumWidth(text.fontMetrics().averageCharWidth() * 7);
}

QLabel*
makeEndLabel(const CableEnd& end, const score::DocumentContext& ctx, QWidget* parent)
{
  auto text = new QLabel{parent};
  text->setObjectName(QStringLiteral("PortCable"));
  text->setTextFormat(Qt::RichText);
  text->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
  text->setText(end.rich);
  text->setToolTip(end.text);
  text->setWordWrap(true);
  takeWidthLeft(*text);
  QObject::connect(
      text, &QLabel::linkActivated, text,
      [&ctx, o = QPointer<const IdentifiedObjectAbstract>{end.target}] {
    selectLater(ctx, o);
  });
  return text;
}

void clearLayout(QLayout& lay)
{
  while(auto item = lay.takeAt(0))
  {
    delete item->widget();
    delete item;
  }
}

class PortCablesWidget final : public PortCableWatcher
{
public:
  PortCablesWidget(
      const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent,
      std::function<void(bool)> onShown = {})
      : PortCableWatcher{port, ctx, parent}
      , m_onShown{std::move(onShown)}
      , m_layout{new score::MarginLess<QVBoxLayout>{this}}
  {
    setObjectName(QStringLiteral("PortCables"));
    m_layout->setContentsMargins(0, 0, 0, 2);
    m_layout->setSpacing(0);
    refresh();
  }

private:
  void rebuild(const Process::Port& port) override
  {
    clearLayout(*m_layout);
    int shown = 0;
    forEachCable(port, [&](const Cable& cable, const Port* other) {
      if(!other)
        return;

      auto row = new QWidget{this};
      auto hl = new score::MarginLess<QHBoxLayout>{row};
      hl->setSpacing(4);
      hl->addWidget(makeSelectButton(cable, m_ctx, row));
      auto text = makeEndLabel(cableEnd(cable, *other), m_ctx, row);
      text->setEnabled(cable.enabled());
      hl->addWidget(text, 1);
      m_layout->addWidget(row);
      shown++;
    });
    setVisible(shown > 0);
    if(m_onShown)
      m_onShown(shown > 0);
  }

  //! Told whether there is any cable, each time they are listed
  std::function<void(bool)> m_onShown;
  QVBoxLayout* m_layout{};
};

//! Shows as much of a text as there is room for.
class ElidedLabel : public QWidget
{
public:
  ElidedLabel(QString text, QString brief, QWidget* parent)
      : QWidget{parent}
      , m_text{std::move(text)}
      , m_brief{std::move(brief)}
  {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  }

  const QString& text() const noexcept { return m_text; }
  void setText(QString text)
  {
    if(text == m_text)
      return;
    m_text = std::move(text);
    updateGeometry();
    update();
  }
  void setElideMode(Qt::TextElideMode m) noexcept { m_elide = m; }
  void setColor(QColor c)
  {
    m_color = c;
    update();
  }

  QSize sizeHint() const override
  {
    return {fontMetrics().horizontalAdvance(m_text) + 2, fontMetrics().height() + 2};
  }
  QSize minimumSizeHint() const override
  {
    return {
        fontMetrics().horizontalAdvance(m_brief) + (m_brief.isEmpty() ? 0 : 2),
        fontMetrics().height() + 2};
  }

protected:
  void paintEvent(QPaintEvent*) override
  {
    if(m_text.isEmpty())
      return;
    QPainter p{this};
    p.setPen(m_color.isValid() && isEnabled() ? m_color
                                              : palette().color(QPalette::WindowText));
    const bool whole = fontMetrics().horizontalAdvance(m_text) <= width();
    p.drawText(
        rect(), Qt::AlignVCenter | Qt::AlignLeft,
        whole || m_brief.isEmpty()
            ? fontMetrics().elidedText(m_text, m_elide, width())
            : m_brief);
  }

private:
  QString m_text, m_brief;
  QColor m_color;
  Qt::TextElideMode m_elide{Qt::ElideRight};
};

//! With the sign of what follows the scenes, as in the rows of scenes and patterns
class PowerBox final : public QCheckBox
{
public:
  using QCheckBox::QCheckBox;

private:
  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    QStyleOptionButton opt;
    initStyleOption(&opt);
    const QRectF box
        = style()->subElementRect(QStyle::SE_CheckBoxIndicator, &opt, this);
    opt.rect = style()->subElementRect(QStyle::SE_CheckBoxContents, &opt, this);
    style()->drawControl(QStyle::CE_CheckBoxLabel, &opt, &p, this);
    const auto ground = palette().color(QPalette::Window);
    const QPointF center{
        std::floor(box.center().x()) + 0.5, std::floor(box.center().y()) + 0.5};
    if(underMouse() || hasFocus())
      score::paintButtonTile(
          p, box, palette(),
          isDown() ? score::ButtonTile::Pressed : score::ButtonTile::Hovered);
    paintLinked(
        p, center, iconColor(isChecked() ? IconState::On : IconState::Off, ground),
        isChecked());
  }
};

/**
 * @brief What can set an inlet: its cables, its address, its scenes.
 *
 * While the list is shown and the inlet plays, it follows the values that each
 * one brings.
 */
class InletSourcesWidget final : public PortCableWatcher
{
public:
  InletSourcesWidget(
      const Process::Inlet& inlet, const score::DocumentContext& ctx, QWidget* parent)
      : PortCableWatcher{inlet, ctx, parent}
      , m_layout{new score::MarginLess<QGridLayout>{this}}
      , m_inlet{&inlet}
  {
    setObjectName(QStringLiteral("PortCables"));
    m_layout->setContentsMargins(4, 0, 0, 4);
    m_layout->setHorizontalSpacing(4);
    m_layout->setVerticalSpacing(0);
    m_layout->setColumnStretch(NameColumn, 1);
    score::setHelp(this, help(inlet));
    if(auto control = qobject_cast<const ControlInlet*>(&inlet))
      connect(control, &ControlInlet::valueChanged, this, [this] { mark(-1); });
    for(auto& fac : ctx.app.interfaces<PortContextMenuFactoryList>())
      fac.onCanFollowChanged(inlet, *this, [this] { schedule(); });
    setVisible(false);
    refresh();
  }

  static QString help(const Process::Inlet& inlet)
  {
    switch(inlet.type())
    {
      case PortType::Audio:
        return QObject::tr(
            "Checked: this source is heard. All those which are checked are mixed.\n"
            "Unchecked: silent, but its cable or address is kept.");
      case PortType::Midi:
        return QObject::tr(
            "Checked: the notes and messages of this source are received, along with "
            "those of the others.\n"
            "Unchecked: ignored, but its cable or address is kept.");
      case PortType::Texture:
      case PortType::Geometry:
        return QObject::tr(
            "Checked: this source is received.\n"
            "Unchecked: ignored, but its cable or address is kept.");
      case PortType::Message:
        break;
    }
    auto text = QObject::tr(
        "Checked: this source may set the value. The most recent value wins.\n"
        "Unchecked: ignored, but its cable, address or table is kept.");
    if(qobject_cast<const ControlInlet*>(&inlet))
      text += '\n' + QObject::tr("Nothing checked: only the value you set by hand.");
    return text;
  }

  //! Whether there is anything to list
  bool any() const noexcept { return !m_rows.empty(); }
  //! What is on
  const QStringList& summary() const noexcept { return m_summary; }
  QString help() const { return m_inlet ? help(*m_inlet) : QString{}; }

  std::function<void()> changed;

protected:
  void showEvent(QShowEvent* e) override
  {
    PortCableWatcher::showEvent(e);
    if(!m_timer && m_port && m_port->type() == PortType::Message)
      m_timer = startTimer(
          std::max(1, score::AppContext().applicationSettings.uiEventRate));
  }

  void resizeEvent(QResizeEvent* e) override
  {
    PortCableWatcher::resizeEvent(e);
    const bool narrow = width() < fontMetrics().averageCharWidth() * 48;
    if(std::exchange(m_narrow, narrow) == narrow)
      return;
    for(auto& row : m_rows)
    {
      m_layout->removeWidget(row.info);
      place(row);
    }
  }

  void hideEvent(QHideEvent* e) override
  {
    PortCableWatcher::hideEvent(e);
    if(m_timer)
      killTimer(std::exchange(m_timer, 0));
    unfollow();
  }

  void timerEvent(QTimerEvent* e) override
  {
    if(e->timerId() != m_timer)
      return PortCableWatcher::timerEvent(e);
    if(!m_inlet || m_pending)
      return;
    if(const auto process = parentProcess(m_inlet.data());
       process && !process->executing())
      return unfollow();
    if(m_values && !m_values->valid())
      unfollow();
    if(!m_values)
    {
      const auto running = Execution::runningContext(m_ctx);
      if(!running || m_rows.empty())
        return;
      m_values
          = std::make_unique<Execution::SourcesWatch>(*m_inlet, *running, m_cables);
      if(!m_values->valid())
        m_values.reset();
      return;
    }
    if(m_values->read(m_state))
      showValues();
  }

private:
  enum Column
  {
    CheckColumn,
    SelectColumn,
    NameColumn,
    InfoColumn,
    MoveColumn
  };
  struct Row
  {
    ossia::inlet_watch::kind kind{};
    int cable{-1};
    bool on{};
    QCheckBox* check{};
    //! With the value and the mark: after the name, or below it
    QWidget* info{};
    ElidedLabel* value{};
    ElidedLabel* mark{};
  };

  void place(const Row& row)
  {
    const int r = 2 * int(&row - m_rows.data());
    if(m_narrow)
      m_layout->addWidget(row.info, r + 1, NameColumn, 1, MoveColumn - NameColumn + 1);
    else
      m_layout->addWidget(row.info, r, InfoColumn);
    row.info->setVisible(!m_narrow || !row.value->text().isEmpty());
  }

  void setValue(const Row& row, const QString& text)
  {
    row.value->setText(text);
    row.value->setMinimumWidth(std::clamp(
        row.value->sizeHint().width(),
        fontMetrics().horizontalAdvance(QStringLiteral("0.000")) + 2,
        fontMetrics().averageCharWidth() * 14));
    if(m_narrow && row.info->isHidden() == !text.isEmpty())
      row.info->setVisible(!text.isEmpty());
  }

  void unfollow()
  {
    if(!std::exchange(m_values, nullptr))
      return;
    for(auto& row : m_rows)
      if(row.on)
        setValue(row, {});
    mark(-1);
  }

  void mark(int source)
  {
    for(auto& row : m_rows)
      row.mark->setText(
          row.on && source >= 0 && indexOf(row) == source
              ? QObject::tr("< sets the value now")
              : QString{});
  }

  //! In ossia::inlet_watch::state
  int indexOf(const Row& row) const noexcept
  {
    switch(row.kind)
    {
      case ossia::inlet_watch::cable:
        return row.cable;
      case ossia::inlet_watch::address:
        return int(m_cables.size());
      case ossia::inlet_watch::direct:
        break;
    }
    return int(m_cables.size()) + 1;
  }

  QString shown(const ossia::inlet_watch::source& s) const
  {
    if(!s.any)
      return {};
    switch(s.value.get_type())
    {
      case ossia::val_type::STRING: {
        const auto str = s.short_text();
        auto res = QString::fromUtf8(str.data(), str.size());
        return s.size > str.size() ? res + QStringLiteral("\u2026") : res;
      }
      case ossia::val_type::LIST:
      case ossia::val_type::MAP:
        return countText(int(s.size));
      case ossia::val_type::FLOAT:
        return QString::number(s.value.get<float>(), 'f', 3);
      default:
        break;
    }
    if(auto control = qobject_cast<const ControlInlet*>(m_inlet.data()))
      return shownValue(*control, s.value);
    return State::convert::toPrettyString(s.value);
  }

  void showValues()
  {
    for(auto& row : m_rows)
      if(const int i = indexOf(row); row.on && ossia::valid_index(i, m_state.sources))
        setValue(row, shown(m_state.sources[i]));
    mark(m_state.current);
  }

  Row& addRow(const QString& name, ossia::inlet_watch::kind kind, bool on)
  {
    const int r = 2 * int(m_rows.size());
    auto& row = m_rows.emplace_back();
    row.kind = kind;
    row.on = on;
    row.check = kind == ossia::inlet_watch::direct ? new PowerBox{name, this}
                                                   : new QCheckBox{name, this};
    row.check->setObjectName(QStringLiteral("SourceEnabled"));
    row.check->setChecked(on);
    score::setHelp(row.check, help(*m_inlet));
    m_layout->addWidget(row.check, r, CheckColumn);

    row.info = new QWidget{this};
    auto info = new score::MarginLess<QHBoxLayout>{row.info};
    info->setSpacing(8);
    row.value = new ElidedLabel{on ? QString{} : QObject::tr("off, kept"), {}, row.info};
    row.value->setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("0.000")));
    row.value->setObjectName(QStringLiteral("SourceValue"));
    row.value->setEnabled(on);
    info->addWidget(row.value);

    row.mark = new ElidedLabel{{}, QStringLiteral("<"), row.info};
    row.mark->setObjectName(QStringLiteral("SourceMark"));
    row.mark->setColor(score::Skin::instance().Base3.color());
    score::setHelp(row.mark, QObject::tr("Sets the value now"));
    info->addWidget(row.mark);
    info->addStretch(1);
    place(row);
    return row;
  }

  void rebuild(const Process::Port&) override
  {
    int focused = -1;
    for(int i = 0; i < std::ssize(m_rows); i++)
      if(m_rows[i].check->hasFocus())
        focused = i;

    clearLayout(*m_layout);
    m_rows.clear();
    const auto before = std::exchange(m_cables, {});
    const auto& inlet = *m_inlet;

    int cables = 0;
    QStringList on;
    const bool movable = inlet.cables().size() > 1;
    forEachCable(inlet, [&](const Cable& cable, const Port* other) {
      if(!other)
        return;
      const auto end = cableEnd(cable, *other);
      auto& row
          = addRow(QObject::tr("Cable"), ossia::inlet_watch::cable, cable.enabled());
      const int r = 2 * (int(m_rows.size()) - 1);
      row.cable = int(m_cables.size());
      m_cables.push_back(&cable);
      connect(
          row.check, &QCheckBox::toggled, this,
          [this, c = QPointer<const Cable>{&cable}](bool b) {
        if(c && c->enabled() != b)
          CommandDispatcher<>{m_ctx.commandStack}.submit(new SetCableEnabled{*c, b});
      });
      m_layout->addWidget(makeSelectButton(cable, m_ctx, this), r, SelectColumn);
      auto text = makeEndLabel(end, m_ctx, this);
      addName(text, end.text);
      if(movable)
      {
        auto move = new QWidget{this};
        auto hl = new score::MarginLess<QHBoxLayout>{move};
        hl->setSpacing(0);
        hl->addWidget(makeMoveButton(inlet, cable, 1, move));
        hl->addWidget(makeMoveButton(inlet, cable, -1, move));
        m_layout->addWidget(move, r, MoveColumn);
      }
      if(cable.enabled() && ++cables == 1)
        on.push_back(end.text);
    });
    if(cables > 1)
      on = {QObject::tr("%1 cables").arg(cables)};

    if(inlet.address().isSet())
    {
      const bool enabled = inlet.addressUse() != AddressUse::Off;
      auto& row = addRow(QObject::tr("Address"), ossia::inlet_watch::address, enabled);
      connect(row.check, &QCheckBox::toggled, this, [this](bool b) {
        if(m_inlet && (m_inlet->addressUse() != AddressUse::Off) != b)
          CommandDispatcher<>{m_ctx.commandStack}.submit(
              new SetAddressEnabled{*m_inlet, b});
      });
      const auto address = inlet.address().toString();
      const bool idle = enabled
                        && AddressStatus::of(inlet, m_ctx).kind != AddressStatus::Used;
      const auto shown
          = idle ? QObject::tr("%1 (while the cables are idle)").arg(address) : address;
      auto text = new ElidedLabel{shown, {}, this};
      text->setObjectName(QStringLiteral("SourceAddress"));
      text->setElideMode(idle ? Qt::ElideMiddle : Qt::ElideLeft);
      addName(text, shown);
      if(enabled)
        on.push_back(cables || inlet.sceneFollow() ? QObject::tr("address") : address);
    }

    const bool scenes = ossia::any_of(
        m_ctx.app.interfaces<PortContextMenuFactoryList>(),
        [&](const PortContextMenuFactory& fac) { return fac.canFollow(inlet); });
    if(const auto follow = inlet.savedSceneFollow();
       follow && (scenes || !follow->automatic))
    {
      auto& row = addRow(QObject::tr("Scenes"), ossia::inlet_watch::direct, follow->enabled);
      connect(row.check, &QCheckBox::toggled, this, [this](bool b) {
        if(!m_inlet || !m_inlet->savedSceneFollow()
           || m_inlet->savedSceneFollow()->enabled == b)
          return;
        std::optional next{*m_inlet->savedSceneFollow()};
        next->enabled = b;
        CommandDispatcher<>{m_ctx.commandStack}.submit(
            new SetSceneFollow{*m_inlet, std::move(next)});
      });
      auto text = new QLabel{this};
      text->setObjectName(QStringLiteral("SourceScenes"));
      const auto name = follow->automatic
                            ? QObject::tr("automatic")
                            : countText(int(ossia::count_if(
                                follow->patterns,
                                [](const auto& p) {
        return p.second != Id<StepPattern>{}
               && p.first.val() < SceneSettings::firstUnknown;
      }) + follow->values.size()));
      const auto control = qobject_cast<const ControlInlet*>(&inlet);
      if(control && !control->patterns().empty())
        text->setText(name);
      else
        text->setText(
            QStringLiteral("<a href=\"scenes\">%1</a>").arg(name.toHtmlEscaped()));
      connect(
          text, &QLabel::linkActivated, this,
          [this] {
        if(!m_inlet)
          return;
        for(auto& fac : m_ctx.app.interfaces<PortContextMenuFactoryList>())
          if(fac.openFollowedValues(*m_inlet, m_ctx))
            return;
        showInspectorMenu(*m_inlet, m_ctx, QCursor::pos());
      }, Qt::QueuedConnection);
      addName(text, name);
      if(follow->enabled && scenes)
        on.push_back(on.empty() ? QObject::tr("Scenes") : QObject::tr("scenes"));
    }

    if(!on.empty())
      m_summary = std::move(on);
    else if(qobject_cast<const ControlInlet*>(&inlet))
      m_summary = {QObject::tr("Set by hand")};
    else
      m_summary = {QObject::tr("Nothing")};

    // What each one brought last is kept, unless they are not the same anymore
    if(m_cables != before)
      unfollow();
    else if(m_values)
      showValues();

    if(ossia::valid_index(focused, m_rows))
      m_rows[focused].check->setFocus();
    if(changed)
      changed();
  }

  void addName(QWidget* text, const QString& plain)
  {
    const int row = int(m_rows.size()) - 1;
    takeWidthLeft(*text);
    text->setEnabled(m_rows[row].on);
    text->setToolTip(plain);
    m_layout->addWidget(text, 2 * row, NameColumn);
  }

  //! Moves the cable above (1) or below (-1) its neighbour.
  QToolButton*
  makeMoveButton(const Inlet& inlet, const Cable& cable, int by, QWidget* parent)
  {
    auto b = new score::ArrowButton{by > 0 ? Qt::UpArrow : Qt::DownArrow, parent};
    b->setObjectName(by > 0 ? QStringLiteral("RaiseCable") : QStringLiteral("LowerCable"));
    score::setHelp(
        b, by > 0 ? tr("Move the cable up: images are drawn over those below")
                  : tr("Move the cable down: images are drawn under those above"));
    connect(
        b, &QToolButton::clicked, this,
        [this, in = QPointer<const Inlet>{&inlet}, c = QPointer<const Cable>{&cable},
         by] {
      if(!in || !c)
        return;
      auto cables = orderedCables(*in, m_ctx);
      const auto it = ossia::find(cables, c.data());
      if(it == cables.end())
        return;
      const auto other = std::distance(cables.begin(), it) + by;
      if(!ossia::valid_index(other, cables))
        return;
      std::iter_swap(it, cables.begin() + other);
      CommandDispatcher<>{m_ctx.commandStack}.submit<ReorderCables>(*in, cables, m_ctx);
    });
    return b;
  }

  QGridLayout* m_layout{};
  QPointer<const Inlet> m_inlet;
  std::vector<Row> m_rows;
  //! The ones of the rows: the cables that go refresh the list first
  std::vector<const Cable*> m_cables;
  QStringList m_summary;
  std::unique_ptr<Execution::SourcesWatch> m_values;
  ossia::inlet_watch::state m_state;
  int m_timer{};
  bool m_narrow{};
};

//! Its popup is the list of sources, in the inspector itself.
class SourcesComboBox final : public QComboBox
{
public:
  SourcesComboBox(InletSourcesWidget& list, QWidget* parent)
      : QComboBox{parent}
      , m_list{&list}
  {
    setObjectName(QStringLiteral("From"));
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setMinimumContentsLength(4);
    addItem({});
    score::setHelp(this, list.help());
  }

  void setSummary(const QStringList& sources)
  {
    m_summary = sources;
    if(m_list)
      setToolTip(
          sources.join(separator) + QStringLiteral("\n\n") + m_list->help());
    elide();
  }

  void showPopup() override
  {
    if(m_list)
      m_list->setVisible(m_list->isHidden() && m_list->any());
  }

protected:
  void wheelEvent(QWheelEvent* e) override { e->ignore(); }
  void resizeEvent(QResizeEvent* e) override
  {
    QComboBox::resizeEvent(e);
    elide();
  }
  void showEvent(QShowEvent* e) override
  {
    QComboBox::showEvent(e);
    elide();
  }

private:
  void elide()
  {
    QStyleOptionComboBox opt;
    initStyleOption(&opt);
    const auto room = style()
                          ->subControlRect(
                              QStyle::CC_ComboBox, &opt, QStyle::SC_ComboBoxEditField, this)
                          .width();
    setItemText(0, isVisible() ? fitted(room - 6) : m_summary.join(separator));
  }

  //! Only the name of the first source is cut: that there are others stays.
  QString fitted(int room) const
  {
    const auto fm = fontMetrics();
    const auto whole = m_summary.join(separator);
    if(m_summary.size() < 2 || fm.horizontalAdvance(whole) <= room)
      return fm.elidedText(whole, Qt::ElideRight, room);
    const QString others = separator + m_summary.mid(1).join(separator);
    if(const int left = room - fm.horizontalAdvance(others);
       left >= 6 * fm.averageCharWidth())
      return QString{
          fm.elidedText(m_summary.front(), Qt::ElideRight, left) + others};
    return fm.elidedText(
        QObject::tr("%1 sources").arg(m_summary.size()), Qt::ElideRight, room);
  }

  static constexpr QLatin1String separator{", "};
  QStringList m_summary;
  QPointer<InletSourcesWidget> m_list;
};

class AddressStatusIndicator final : public PortCableWatcher
{
public:
  AddressStatusIndicator(
      const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent)
      : PortCableWatcher{port, ctx, parent}
      , m_icon{new QLabel{this}}
  {
    setObjectName(QStringLiteral("AddressStatus"));
    auto lay = new score::MarginLess<QHBoxLayout>{this};
    lay->addWidget(m_icon);
    refresh();
  }

private:
  void rebuild(const Process::Port& port) override
  {
    // Followed for their type only
    forEachCable(port, [](const Cable&, const Port*) {});

    const auto st = AddressStatus::of(port, m_ctx);
    setVisible(st.kind != AddressStatus::Used);
    if(st.kind == AddressStatus::Used)
      return;

    const auto icon = st.kind == AddressStatus::Unused
                          ? QStringLiteral(":/icons/message_warning.png")
                          : QStringLiteral(":/icons/message_information.png");
    m_icon->setPixmap(QIcon{icon}.pixmap(QSize{14, 14}, devicePixelRatioF()));
    score::setHelp(this, st.reason);
    setProperty("addressStatus", int(st.kind));
  }

  QLabel* m_icon{};
};
}

QWidget* PortWidgetSetup::makeCablesWidget(
    const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent)
{
  return new PortCablesWidget{port, ctx, parent};
}

void PortWidgetSetup::addCablesRow(
    const Process::Port& port, const score::DocumentContext& ctx, Inspector::Layout& lay,
    QWidget* parent)
{
  auto* field = new QWidget{parent};
  auto* vl = new score::MarginLess<QVBoxLayout>{field};
  auto* none = new QLineEdit{field};
  none->setPlaceholderText(QObject::tr("None"));
  none->setEnabled(false);
  vl->addWidget(none);
  auto* cables = new PortCablesWidget{
      port, ctx, field, [none](bool any) { none->setVisible(!any); }};
  vl->addWidget(cables);
  lay.addRow(QObject::tr("Cable"), field);
}

QWidget* PortWidgetSetup::withAddressStatus(
    const Process::Port& port, QWidget* address_widget,
    const score::DocumentContext& ctx, QWidget* parent)
{
  auto widg = new QWidget{parent};
  auto lay = new score::MarginLess<QHBoxLayout>{widg};
  lay->setSpacing(2);
  address_widget->setParent(widg);
  lay->addWidget(address_widget, 1);
  lay->addWidget(new AddressStatusIndicator{port, ctx, widg});
  return widg;
}

//! A hidden widget still takes the spacing of its row
static void showRow([[maybe_unused]] QWidget& widget, [[maybe_unused]] bool visible)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
  if(auto* parent = widget.parentWidget())
    if(auto* form = qobject_cast<QFormLayout*>(parent->layout());
       form && form->indexOf(&widget) >= 0)
      form->setRowVisible(&widget, visible);
#endif
}

void PortWidgetSetup::Drawer::setOpen(bool open) const
{
  widget->setVisible(open);
  showRow(*widget, open);
  button->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
  button->update();
}

//! Shows the name of a port as its node does, and follows it
static void showDisplayName(const Port& port, QLabel& label)
{
  label.setText(displayName(port));
  auto update = [&port, &label] { label.setText(displayName(port)); };
  QObject::connect(&port, &Port::nameChanged, &label, update);
  QObject::connect(&port, &Port::exposedChanged, &label, update);
}

static void
setupInspectorMenu(const Port& port, const score::DocumentContext& ctx, QWidget& header)
{
  if(!qobject_cast<const Inlet*>(&port) && !qobject_cast<const ControlOutlet*>(&port))
    return;
  header.setContextMenuPolicy(Qt::CustomContextMenu);
  QObject::connect(
      &header, &QWidget::customContextMenuRequested, &header,
      [&header, &port, &ctx](const QPoint& pos) {
    showInspectorMenu(port, ctx, header.mapToGlobal(pos));
  });
}

void PortWidgetSetup::setupSources(
    const Inlet& inlet, const score::DocumentContext& ctx, Inspector::Layout& lay,
    QWidget* parent)
{
  auto list = new InletSourcesWidget{inlet, ctx, parent};
  auto from = new SourcesComboBox{*list, parent};
  auto label = lay.addRow(QObject::tr("From"), nullptr, from);
  lay.addRow(list);

  list->changed = [list, from, label] {
    from->setSummary(list->summary());
    const bool shown = list->any();
    from->setVisible(shown);
    label->setVisible(shown);
    showRow(*from, shown);
    if(!shown)
      list->setVisible(false);
  };
  list->changed();
}

PortWidgetSetup::Drawer PortWidgetSetup::setupWithDrawer(
    const Process::Port& port, QWidget* main, const score::DocumentContext& ctx,
    Inspector::Layout& lay, QWidget* parent)
{
  auto advBtn = new PortButton{port, nullptr};
  auto label = lay.addRow(QString{}, advBtn, main);
  showDisplayName(port, *label);
  // The description shows in the help panel from the label and the main
  // widget too, not only from the port
  if(const auto& desc = port.description(); !desc.isEmpty())
  {
    score::setHelp(label, desc);
    score::setHelp(main, desc);
  }

  auto sw = new QWidget{parent};
  sw->setObjectName(QStringLiteral("PortDrawer"));
  sw->setProperty(Inspector::Form::details_property, true);
  auto inner = new Inspector::Layout{sw};
  inner->setContentsMargins(0, 3, 0, 3);

  QObject::connect(advBtn, &QToolButton::clicked, sw, [sw, advBtn] {
    Drawer{sw, nullptr, advBtn}.setOpen(!sw->isVisible());
  });

  setupInspectorMenu(port, ctx, *label);

  // Closed or open once it is in the form, whose row it hides
  sw->setVisible(false);
  return {sw, inner, advBtn};
}

void PortWidgetSetup::Drawer::openWithCables(const Process::Port& port) const
{
  if(!port.cables().empty())
    setOpen(true);
  // Only the first cable: the user may have closed it since
  QObject::connect(
      &port, &Port::cablesChanged, widget,
      [d = *this, &port, had = !port.cables().empty()]() mutable {
    const bool has = !port.cables().empty();
    if(has && !had)
      d.setOpen(true);
    had = has;
  });
}

//! What feeds an inlet, or where an outlet goes
static void addConnections(
    const Port& port, const score::DocumentContext& ctx,
    const PortWidgetSetup::Drawer& drawer)
{
  if(auto inlet = qobject_cast<const Inlet*>(&port))
    PortWidgetSetup::setupSources(*inlet, ctx, *drawer.layout, drawer.widget);
  else
    PortWidgetSetup::addCablesRow(port, ctx, *drawer.layout, drawer.widget);
}

PortAddressComboBox* PortWidgetSetup::setupAddressPort(
    const Process::Port& port, const score::DocumentContext& ctx,
    Inspector::Layout& lay, QWidget* parent)
{
  auto combo = makePortAddressCombo(port, ctx, parent);
  auto drawer
      = setupWithDrawer(port, withAddressStatus(port, combo, ctx, parent), ctx, lay, parent);
  auto outlet = qobject_cast<const Outlet*>(&port);
  const bool propagates
      = outlet && port.type() != PortType::Audio && port.type() != PortType::Message;
  if(propagates)
    setupPropagate(*outlet, ctx, *drawer.layout, drawer.widget);
  addConnections(port, ctx, drawer);
  lay.addRow(drawer.widget);
  drawer.setOpen(propagates && isMarkedPropagated(*outlet));
  drawer.openWithCables(port);
  return combo;
}

QString PortWidgetSetup::propagateHelp(const Process::Outlet& outlet)
{
  if(leavesByOutputs(outlet))
    return QObject::tr("Cable this output to Outputs");
  return QObject::tr("Send this output to the parent interval");
}

void PortWidgetSetup::setupPropagate(
    const Process::Outlet& outlet, const score::DocumentContext& ctx,
    Inspector::Layout& lay, QWidget* parent)
{
  auto cb = new QCheckBox{parent};
  cb->setObjectName(QStringLiteral("Propagate"));
  score::setHelp(cb, QObject::tr("Propagate"), propagateHelp(outlet));
  cb->setChecked(isMarkedPropagated(outlet));
  lay.addRow(QObject::tr("Propagate"), cb, nullptr);
  QObject::connect(cb, &QCheckBox::toggled, &outlet, [&ctx, &outlet](bool ok) {
    setPropagates(outlet, ok, ctx);
  });
  // Some are queued: it can go away before
  const auto sync = [outlet = QPointer{&outlet}, cb] {
    if(!outlet)
      return;
    const QSignalBlocker block{cb};
    cb->setChecked(isMarkedPropagated(*outlet));
  };
  QObject::connect(&outlet, &Outlet::propagateChanged, cb, sync);
  QObject::connect(&outlet, &Port::cablesChanged, cb, sync, Qt::QueuedConnection);
  QObject::connect(&outlet, &Port::cableSwitched, cb, sync, Qt::QueuedConnection);
}

void PortWidgetSetup::setupAlone(
    const Port& port, const score::DocumentContext& ctx, Inspector::Layout& lay,
    QWidget* parent)
{
  auto drawer = setupWithDrawer(
      port, makeAddressWidget(port, ctx, parent), ctx, lay, parent);
  addConnections(port, ctx, drawer);
  lay.addRow(drawer.widget);
  drawer.setOpen(false);
  drawer.openWithCables(port);
}

void PortWidgetSetup::setupInInspector(
    const Port& port, const score::DocumentContext& ctx, Inspector::Layout& lay,
    QWidget* parent)
{
  auto fact = ctx.app.interfaces<PortFactoryList>().get(port.concreteKey());
  if(fact)
  {
    if(auto inlet = qobject_cast<const Inlet*>(&port))
      return fact->setupInletInspector(*inlet, ctx, parent, lay, parent);
    if(auto outlet = qobject_cast<const Outlet*>(&port))
      return fact->setupOutletInspector(*outlet, ctx, parent, lay, parent);
  }
  setupAlone(port, ctx, lay, parent);
}

void PortWidgetSetup::setupInLayout(
    const Port& port, const score::DocumentContext& ctx, Inspector::Layout& lay,
    QWidget* parent)
{
  auto edit = makeAddressWidget(port, ctx, parent);
  if(const auto& desc = port.description(); !desc.isEmpty())
    score::setHelp(edit, desc);
  lay.addRow(QObject::tr("Address"), edit);
}

void PortWidgetSetup::setupControl(
    const Process::Port& port, QWidget* control, const score::DocumentContext& ctx,
    Inspector::Layout& vlay, QWidget* parent)
{
  auto drawer = setupWithDrawer(port, control, ctx, vlay, parent);
  auto inlet = qobject_cast<const Inlet*>(&port);
  if(inlet)
    setupSources(*inlet, ctx, vlay, parent);
  setupInLayout(port, ctx, *drawer.layout, drawer.widget);
  if(!inlet)
    addCablesRow(port, ctx, *drawer.layout, drawer.widget);
  drawer.layout->addRow(makeScriptableWidget(port, ctx, drawer.widget));
  vlay.addRow(drawer.widget);
  drawer.setOpen(port.address().isSet() || port.scriptable());
}

QWidget* PortWidgetSetup::makeAddressWidget(
    const Port& port, const score::DocumentContext& ctx, QWidget* parent)
{
  using namespace Device;
  auto edit = new AddressAccessorEditWidget{ctx, parent};
  edit->setAddress(port.address());

  QObject::connect(
      &port, &Port::addressChanged, edit, [edit](const State::AddressAccessor& addr) {
        if(addr != edit->address().address)
        {
          edit->setAddress(addr);
        }
      });

  QObject::connect(
      edit, &AddressAccessorEditWidget::addressChanged, parent,
      [&port, &ctx](const auto& newAddr) {
    if(newAddr.address == port.address())
      return;

    auto proc = Process::parentProcess(&port);
    score::Command* cmd = proc ? proc->changePortAddress(port, newAddr) : nullptr;
    if(!cmd)
      cmd = new Process::ChangePortAddress{port, newAddr.address};
    CommandDispatcher<>{ctx.dispatcher}.submit(cmd);
      });

  return withAddressStatus(port, edit, ctx, parent);
}

QWidget* PortWidgetSetup::makeScriptableWidget(
    const Port& port, const score::DocumentContext& ctx, QWidget* parent)
{
  auto widg = new QWidget{parent};
  // The columns of the other rows: the box in the slot, the name in the field
  auto lay = new score::MarginLess<QHBoxLayout>{widg};
  lay->setSpacing(3);

  auto check = new QCheckBox{widg};
  // The widget may outlive a port that its process removes
  const QPointer<const Port> guard{&port};
  // Controls of a scriptable process are always published
  auto showPublished = [check, guard] {
    if(!guard)
      return;
    const auto& port = *guard;
    const bool withProcess = LocalTree::publishedWithProcess(port);
    const QSignalBlocker block{check};
    check->setChecked(port.scriptable() || withProcess);
    check->setEnabled(!withProcess);
  };
  showPublished();
  if(auto proc = Process::parentProcess(&port))
    QObject::connect(proc, &ProcessModel::scriptableChanged, check, showPublished);
  score::setHelp(
      check, QObject::tr("Publish this control in the local device, under "
                         "score:/controls, so that states, automations, scripts "
                         "and remote controllers reach it by name."));
  QObject::connect(check, &QCheckBox::toggled, widg, [guard, &ctx](bool b) {
    if(guard && b != guard->scriptable())
      CommandDispatcher<>{ctx.commandStack}.submit<SetPortScriptable>(*guard, b);
  });
  QObject::connect(&port, &Port::scriptableChanged, check, showPublished);

  auto name = new QLineEdit{port.exposed(), widg};
  name->setObjectName(QStringLiteral("ScriptName"));
  name->setPlaceholderText(QObject::tr("Scripting name"));
  auto showAddress = [name, guard] {
    if(guard)
      name->setToolTip(LocalTree::scriptableAddress(*guard).toString());
  };
  showAddress();
  QObject::connect(name, &QLineEdit::editingFinished, widg, [name, guard, &ctx] {
    if(!guard)
      return;
    const auto& port = *guard;
    const auto txt = name->text();
    if(!txt.isEmpty() && txt != port.exposed())
      CommandDispatcher<>{ctx.commandStack}.submit<SetPortScriptingName>(port, txt);
  });
  QObject::connect(
      &port, &Port::exposedChanged, name, [name, showAddress](const QString& n) {
    if(n != name->text())
      name->setText(n);
    showAddress();
  });
  QObject::connect(&port, &Port::scriptableChanged, name, [showAddress](bool) {
    showAddress();
  });

  auto label = new Inspector::RowLabel{QObject::tr("Scriptable"), check, widg};
  label->setBuddy(check);
  lay->addWidget(label);
  lay->addWidget(name, 1);
  return widg;
}
}
