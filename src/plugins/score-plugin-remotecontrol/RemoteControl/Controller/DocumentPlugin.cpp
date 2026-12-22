#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>

#include <Engine/ApplicationPlugin.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <RemoteControl/Controller/DocumentPlugin.hpp>
#include <RemoteControl/Controller/RemoteControlProvider.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace RemoteControl::Controller
{

DocumentPlugin::DocumentPlugin(const score::DocumentContext& doc, QObject* parent)
    : score::DocumentPlugin{doc, "RemoteControl::Controller::DocumentPlugin", parent}
{
  connect(
      &doc.selectionStack, &score::SelectionStack::currentSelectionChanged, this,
      &DocumentPlugin::on_selectionChanged);
}

DocumentPlugin::~DocumentPlugin() { }

void DocumentPlugin::on_selectionChanged(const Selection& old, const Selection& current)
{
  deselectProcess();

  if(current.size() == 1)
  {
    if(auto p = qobject_cast<Process::ProcessModel*>(current.at(0)))
    {
      if(p->flags() & Process::ProcessFlags::ControlSurface)
      {
        selectProcess(*p);
        return;
      }
    }
  }
}

void DocumentPlugin::deselectProcess()
{
  m_currentProcess = nullptr;
  m_currentControls.clear();
  m_offset = 0;

  for(const auto& connection : m_currentConnections)
    QObject::disconnect(connection);
  m_currentConnections.clear();

  updateDisplay();
}

static void publishValue(
    Process::RemoteControlInterface& rc, DocumentPlugin::ControllerHandle handle,
    Process::ControlInlet* inlet, const ossia::value& value)
{
  double current{}, low{}, high{};
  if(inlet)
  {
    auto choices = [&](const auto& control) {
      const int index = control.indexOfValue(value);
      if(index >= 0)
      {
        current = index;
        high = double(control.getValues().size()) - 1.;
      }
    };
    if(auto* combo = qobject_cast<Process::ComboBox*>(inlet))
      choices(*combo);
    else if(auto* enumeration = qobject_cast<Process::Enum*>(inlet))
      choices(*enumeration);
    else if(auto* b = value.target<bool>())
    {
      current = *b;
      high = 1.;
    }
    else if(value.target<int>() || value.target<float>())
    {
      const auto& domain = inlet->domain().get();
      const auto min = domain.get_min(), max = domain.get_max();
      if(min.valid() && max.valid())
      {
        current = ossia::convert<double>(value);
        low = ossia::convert<double>(min);
        high = ossia::convert<double>(max);
      }
    }
  }
  rc.controlValueChanged(handle, value);
  rc.controlIndicatorChanged(handle, current, low, high);
}

void DocumentPlugin::on_controlChanged(
    Process::ControlInlet* inl, int idx, const ossia::value& v)
{
  idx -= m_offset;
  if(idx < 0)
    return;
  for(auto& ctl : this->m_controllers)
  {
    int n = ctl.maps.size();
    if(n <= idx)
    {
      idx -= n;
      continue;
    }
    // A queued update may arrive after the slot has been remapped.
    const auto& map = ctl.maps[idx];
    if(map.inlet == inl)
      publishValue(*ctl.controller, map.handle, inl, v);
    return;
  }
}

void DocumentPlugin::selectProcess(Process::ProcessModel& p)
{
  m_currentControls.clear();
  m_currentProcess = &p;
  m_offset = 0;
  auto& vec = m_currentConnections;

  // 1. Connect the controls of the process
  for(auto& inl : p.inlets())
  {
    if(auto ctl = qobject_cast<Process::ControlInlet*>(inl))
    {
      auto t = ctl->value().get_type();
      if(t != ossia::val_type::BOOL && t != ossia::val_type::INT
         && t != ossia::val_type::FLOAT && t != ossia::val_type::IMPULSE
         && !qobject_cast<Process::Enum*>(ctl) && !qobject_cast<Process::ComboBox*>(ctl))
        continue;
      int idx = m_currentControls.size();
      m_currentControls.push_back(ctl);
      // Setup the link
      auto con = connect(
          ctl, &Process::ControlInlet::valueChanged, this,
          [this, inlet = QPointer{ctl}, idx](const ossia::value& v) {
        if(inlet)
          on_controlChanged(inlet, idx, v);
      },
          Qt::QueuedConnection);
      vec.push_back(con);
    }
  }

  // 2. Update whenever the process changes
  {
    vec.push_back(connect(
        &p, &Process::ProcessModel::inletsChanged, this, &DocumentPlugin::reloadProcess,
        Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection)));
    vec.push_back(connect(
        &p, &Process::ProcessModel::controlAdded, this, &DocumentPlugin::reloadProcess,
        Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection)));
    vec.push_back(connect(
        &p, &Process::ProcessModel::controlRemoved, this, &DocumentPlugin::reloadProcess,
        Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection)));

    vec.push_back(
        connect(&p, &Process::ProcessModel::identified_object_destroying, this, [this] {
      this->deselectProcess();
    }));
  }

  // 3. Update the display
  updateDisplay();
}

void DocumentPlugin::reloadProcess()
{
  auto proc = m_currentProcess;
  this->deselectProcess();
  if(proc)
    this->selectProcess(*proc);
}

int DocumentPlugin::bankSize() const noexcept
{
  int count = 0;
  for(const auto& controller : m_controllers)
    count += int(controller.maps.size());
  return std::max(1, count);
}

void DocumentPlugin::setOffset(int offset)
{
  if(offset == m_offset || offset < 0 || offset >= std::ssize(m_currentControls))
    return;
  m_offset = offset;
  updateDisplay();
}

void DocumentPlugin::connectToEngine()
{
  if(m_controllers.empty())
    return;

  if(!m_engine)
  {
    m_engine = m_context.app.findGuiApplicationPlugin<Engine::ApplicationPlugin>();
  }

  if(m_engine)
  {
    connect(
        &m_engine->execution_ui_clock_timer, &QTimer::timeout, this,
        &DocumentPlugin::on_execTime, Qt::UniqueConnection);
  }
}

void DocumentPlugin::disconnectFromEngine()
{
  if(m_engine)
  {
    disconnect(
        &m_engine->execution_ui_clock_timer, &QTimer::timeout, this,
        &DocumentPlugin::on_execTime);
  }
}

void DocumentPlugin::updateDisplay()
{
  int idx = m_offset;
  for(auto& rc : m_controllers)
  {
    for(auto& map : rc.maps)
    {
      auto* ctl = idx < std::ssize(m_currentControls) ? m_currentControls[idx].data() : nullptr;
      ++idx;
      map.inlet = ctl;
      rc.controller->controlNameChanged(map.handle, ctl ? ctl->name() : QString{});
      publishValue(*rc.controller, map.handle, ctl, ctl ? ctl->value() : ossia::value{});
    }
  }
}

void DocumentPlugin::prevBank(RemoteControlImpl&)
{
  const int size = bankSize();
  if(m_offset > 0)
    setOffset((m_offset - 1) / size * size);
}

void DocumentPlugin::nextBank(RemoteControlImpl&)
{
  const int size = bankSize();
  setOffset((m_offset / size + 1) * size);
}

void DocumentPlugin::prevChannel(RemoteControlImpl&)
{
  setOffset(m_offset - 1);
}

void DocumentPlugin::nextChannel(RemoteControlImpl&)
{
  setOffset(m_offset + 1);
}

std::shared_ptr<Process::RemoteControlInterface> DocumentPlugin::acquireRemoteControlInterface()
{
  auto impl = std::make_shared<RemoteControlImpl>(*this);
  m_controllers.push_back({.controller = impl, .maps = {}});
  connectToEngine();

  return impl;
}

void DocumentPlugin::releaseRemoteControlInterface(
    std::shared_ptr<Process::RemoteControlInterface> impl)
{
  ossia::remove_erase_if(
      m_controllers, [&impl](const Controller& e) { return e.controller == impl; });

  if(m_controllers.empty())
  {
    m_offset = 0;
    disconnectFromEngine();
  }
  else
    updateDisplay();
}

Process::ControlInlet*
DocumentPlugin::control(RemoteControlImpl& c, ControllerHandle index) const
{
  for(const auto& ctls : m_controllers)
  {
    if(ctls.controller.get() != &c)
      continue;
    for(const auto& [handle, inlet] : ctls.maps)
      if(handle == index)
        return inlet;
    break;
  }
  return nullptr;
}

void DocumentPlugin::offsetControl(
    RemoteControlImpl& c, ControllerHandle index, double offset)
{
  auto* inlet = control(c, index);
  if(!inlet || !ossia::safe_isfinite(offset) || offset == 0.)
    return;
  const auto& value = inlet->value();
  using Type = ossia::val_type;
  if(value.get_type() == Type::IMPULSE)
    return;

  // One detent is one entry, including for non-contiguous numeric choices.
  const double steps = std::copysign(std::max(1., std::round(std::abs(offset))), offset);
  auto select = [&](const auto& choices) {
    const int count = choices.getValues().size();
    if(!count)
      return;
    const int current = choices.indexOfValue(value);
    const int next = current < 0 ? (steps > 0 ? 0 : count - 1)
                                 : int(std::clamp(current + steps, 0., double(count - 1)));
    inlet->setValue(choices.valueAtIndex(next));
  };
  if(auto* combo = qobject_cast<Process::ComboBox*>(inlet))
    return select(*combo);
  if(auto* enumeration = qobject_cast<Process::Enum*>(inlet))
    return select(*enumeration);
  if(value.get_type() == Type::BOOL)
    return inlet->setValue(offset > 0.);

  const auto& domain = inlet->domain().get();
  const auto min = domain.get_min();
  const auto max = domain.get_max();
  if(auto current = value.target<int>())
  {
    const double lo = min.valid() ? ossia::convert<int>(min) : std::numeric_limits<int>::lowest();
    const double hi = max.valid() ? ossia::convert<int>(max) : std::numeric_limits<int>::max();
    if(lo <= hi)
      inlet->setValue(int(std::clamp(*current + steps, lo, hi)));
  }
  else if(auto current = value.target<float>())
  {
    double lo = ossia::convert<double>(min);
    double hi = ossia::convert<double>(max);
    if(lo >= hi)
    {
      lo = 0.;
      hi = 1.;
    }
    inlet->setValue(float(std::clamp(*current + (hi - lo) * offset / 100., lo, hi)));
  }
}

void DocumentPlugin::on_execTime()
{
  if(m_controllers.empty())
    return;

  auto t = m_engine->execution().execution_time();

  for(auto& ctl : this->m_controllers)
  {
    ctl.controller->transportChanged(t, 1., 1., 1., 1.);
  }
}
std::vector<Process::RemoteControlInterface::ControllerHandle>
DocumentPlugin::registerControllerGroup(
    RemoteControlImpl& c, Process::RemoteControlInterface::ControllerHint hint, int count)
{
  for(auto& ctls : m_controllers)
  {
    if(ctls.controller.get() == &c)
    {
      if(count <= 0)
        return {};
      std::vector<ControllerHandle> range(count);
      std::iota(range.begin(), range.end(), ctls.nextHandle);
      ctls.nextHandle += count;
      if(hint & Process::RemoteControlInterface::ControllerHint::MapControls)
      {
        for(auto e : range)
        {
          ctls.maps.push_back(Controller::ControlMap{e, nullptr});
        }
        // A layout can acquire new mappings while a process is already selected.
        if(m_currentProcess)
          updateDisplay();
      }

      return range;
    }
  }
  return {};
}
}
