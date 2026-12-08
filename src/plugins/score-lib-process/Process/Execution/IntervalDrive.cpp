#include "IntervalDrive.hpp"

namespace Execution
{
IntervalDrive::IntervalDrive(
    std::shared_ptr<ossia::sync::hub> hub, std::shared_ptr<ossia::sync::endpoint> clock)
    : m_hub{std::move(hub)}
    , m_binding{std::make_shared<ossia::sync::binding>()}
{
  m_binding->ep = std::move(clock);
  m_binding->role = ossia::sync::binding_role::follow;
}

IntervalDrive::~IntervalDrive() = default;

void IntervalDrive::start(ossia::time_interval* parent)
{
  m_parent = parent;
  update();
}

void IntervalDrive::stop()
{
  m_parent = nullptr;
  update();
}

void IntervalDrive::setSettings(const ossia::sync::follow_options& o, bool drive) noexcept
{
  m_binding->options = o;
  m_drive = drive;
  update();
}

void IntervalDrive::update()
{
  const bool want = m_hub && m_parent && m_drive;
  if(want && !m_added)
  {
    m_binding->interval = m_parent;
    m_hub->add(m_binding);
    m_added = true;
  }
  else if(!want && m_added)
  {
    m_hub->remove(m_binding.get());
    m_added = false;
  }
}
}
