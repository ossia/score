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
#include <QToolButton>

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
  // What was folded stays folded
  const bool inputs = !m_inputs || m_inputs->isExpanded();
  const bool outputs = !m_outputs || m_outputs->isExpanded();
  // Without ports there is no new section to replace them
  delete std::exchange(m_inputs, nullptr);
  delete std::exchange(m_outputs, nullptr);

  auto add = [this](
                 const QString& title, const QString& name, const auto& ports,
                 bool expanded) {
    auto* section = new Inspector::Section{title, this};
    section->setObjectName(name);
    section->content()->setObjectName(name + QStringLiteral("Rows"));
    for(auto port : ports)
      PortWidgetSetup::setupInInspector(*port, m_ctx, section->rows(), section->form());
    section->setExpanded(expanded);
    layout()->addWidget(section);
    return section;
  };
  if(!m_process.inlets().empty())
    m_inputs = add(tr("Inputs"), QStringLiteral("PortListInputs"), m_process.inlets(), inputs);
  if(!m_process.outlets().empty())
    m_outputs = add(tr("Outputs"), QStringLiteral("PortListOutputs"), m_process.outlets(), outputs);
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
    connect(&port, &Port::addressChanged, this, &PortCableWatcher::schedule);
    if(auto audio = qobject_cast<const AudioOutlet*>(&port))
      connect(audio, &AudioOutlet::propagateChanged, this, &PortCableWatcher::schedule);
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
    const bool inlet = qobject_cast<const Inlet*>(&port) != nullptr;
    for(const auto& path : port.cables())
    {
      auto cable = path.try_find(m_ctx);
      if(!cable)
        continue;
      connect(cable, &Cable::typeChanged, m_watch, [this] { schedule(); });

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
    while(auto item = m_layout->takeAt(0))
    {
      delete item->widget();
      delete item;
    }
    int shown = 0;
    forEachCable(port, [&](const Cable& cable, const Port* other) {
      if(!other)
        return;
      auto owner = namedOwner(other);

      auto row = new QWidget{this};
      auto hl = new score::MarginLess<QHBoxLayout>{row};
      hl->setSpacing(4);

      auto sel = new QToolButton{row};
      sel->setObjectName(QStringLiteral("SelectCable"));
      sel->setIcon(makeIcons(
          QStringLiteral(":/icons/show_cables_on.png"),
          QStringLiteral(":/icons/show_cables_hover.png"),
          QStringLiteral(":/icons/show_cables_off.png"),
          QStringLiteral(":/icons/show_cables_disabled.png")));
      sel->setIconSize(QSize{16, 16});
      sel->setAutoRaise(true);
      score::setHelp(sel, tr("Select the cable"));
      connect(
          sel, &QToolButton::clicked, sel,
          [&ctx = m_ctx, c = QPointer<const IdentifiedObjectAbstract>{&cable}] {
        selectLater(ctx, c);
      });
      hl->addWidget(sel);

      auto text = new QLabel{row};
      text->setObjectName(QStringLiteral("PortCable"));
      text->setTextFormat(Qt::RichText);
      text->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
      // Cut, with the whole of it in the tip, rather than widening the panel
      text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      QString str;
      if(owner)
        str = QStringLiteral("<a href=\"owner\">%1</a>: ")
                  .arg(ownerName(*owner).toHtmlEscaped());
      str += displayName(*other).toHtmlEscaped();
      if(auto t = cableTypeName(cable.type()); !t.isEmpty())
        str += QStringLiteral(" (%1)").arg(t);
      text->setText(str);
      text->setToolTip(
          (owner ? ownerName(*owner) + QStringLiteral(": ") : QString{})
          + displayName(*other));
      // A port inside another one, such as the gain of an output, is not in
      // the panel of the process
      connect(
          text, &QLabel::linkActivated, text,
          [&ctx = m_ctx, o = QPointer<const IdentifiedObjectAbstract>{
                             other->parent() == owner ? owner : other}] {
        selectLater(ctx, o);
      });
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
  drawer.setOpen(propagates && outlet->propagate());
  drawer.openWithCables(port);
  return combo;
}

QString PortWidgetSetup::propagateHelp(const Process::Outlet& outlet)
{
  if(isInMixedGraph(outlet))
    return QObject::tr(
        "Play this output in its lane or its pad, without a cable.\n"
        "Once it has a cable, only the cable counts.");
  return QObject::tr("Send this output to the parent interval");
}

void PortWidgetSetup::setupPropagate(
    const Process::Outlet& outlet, const score::DocumentContext& ctx,
    Inspector::Layout& lay, QWidget* parent)
{
  auto cb = new QCheckBox{parent};
  cb->setObjectName(QStringLiteral("Propagate"));
  score::setHelp(cb, QObject::tr("Propagate"), propagateHelp(outlet));
  cb->setChecked(outlet.propagate());
  lay.addRow(QObject::tr("Propagate"), cb, nullptr);
  QObject::connect(cb, &QCheckBox::toggled, &outlet, [&ctx, &outlet](bool ok) {
    if(ok != outlet.propagate())
      CommandDispatcher<>{ctx.commandStack}.submit<SetPropagate>(outlet, ok);
  });
  QObject::connect(&outlet, &Outlet::propagateChanged, cb, &QCheckBox::setChecked);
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
