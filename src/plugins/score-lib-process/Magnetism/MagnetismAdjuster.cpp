#include "MagnetismAdjuster.hpp"

#include <score/tools/Debug.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDebug>
#include <QGuiApplication>
namespace Process
{

MagnetismAdjuster::MagnetismAdjuster() noexcept { }

MagnetismAdjuster::~MagnetismAdjuster() noexcept { }

MagneticInfo
MagnetismAdjuster::getPosition(const QObject* obj, TimeVal original) noexcept
{
  if(qApp->keyboardModifiers() & Qt::ControlModifier)
    return {original, false};
  return closestPosition(obj, original);
}

MagneticInfo
MagnetismAdjuster::follow(const QObject* obj, TimeVal original) noexcept
{
  const auto to = getPosition(obj, original);
  showLine(obj, to);
  return to;
}

void MagnetismAdjuster::showLine(const QObject* obj, const MagneticInfo& at) noexcept
{
  for(const auto& h : m_handlers)
    if(h.context && h.line)
      h.line(obj, at);
}

MagneticInfo
MagnetismAdjuster::closestPosition(const QObject* obj, TimeVal original) noexcept
{
  if(!m_enabled)
    return {original, false};

  // For all magnetism handlers registered,
  // find the one which is closest to the origin position
  std::vector<MagneticInfo> results;
  for(auto it = m_handlers.begin(); it != m_handlers.end();)
  {
    if(it->context)
    {
      results.push_back(it->position(obj, original));
      ++it;
    }
    else
    {
      // Cleanup in case a handler got deleted
      it = m_handlers.erase(it);
    }
  }

  // No handler -> no magnetism
  if(results.empty())
    return MagneticInfo{original, false};

  // Find the min of the distances and return the related Position
  auto it = results.begin();

  int64_t min_distance = std::abs((original - *it).impl);
  MagneticInfo min_pos = *it;

  ++it;
  for(; it != results.end(); ++it)
  {
    const int64_t d = std::abs((original - *it).impl);
    if(d < min_distance)
    {
      min_distance = d;
      min_pos = *it;
    }
  }

  // Buggy magnetism implementation somewhere
  if(min_pos.time.impl < 0)
    return MagneticInfo{original, false};

  return min_pos;
}

void MagnetismAdjuster::registerHandler(
    QObject* context, MagnetismHandler h, MagnetismLine line) noexcept
{
  auto it = ossia::find_if(m_handlers, [&](auto& p) { return p.context == context; });
  if(it == m_handlers.end())
    m_handlers.push_back({context, std::move(h), std::move(line)});

  if(context)
  {
    QObject::connect(context, &QObject::destroyed, this, [this, context] {
      qDebug() << "Warning: MagnetismAdjuster::registerHandler: unregistering "
                  "happened in unnatural ways: "
               << context->objectName();
      unregisterHandler(context);
    });
  }
}

void MagnetismAdjuster::unregisterHandler(QObject* context) noexcept
{
  if(!context)
    return;

  auto it = ossia::find_if(m_handlers, [&](auto& p) { return p.context == context; });
  if(it != m_handlers.end())
  {
    m_handlers.erase(it);
    QObject::disconnect(context, nullptr, this, nullptr);
  }
}

score::InterfaceKey MagnetismAdjuster::static_interfaceKey() noexcept
{
  return_uuid("7924a16c-089a-4659-828f-c48d5c68447a");
}
score::InterfaceKey MagnetismAdjuster::interfaceKey() const noexcept
{
  return static_interfaceKey();
}

void MagnetismAdjuster::insert(std::unique_ptr<score::InterfaceBase>)
{
  SCORE_ABORT;
}

void MagnetismAdjuster::optimize() noexcept { }

}
