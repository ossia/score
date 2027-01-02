#pragma once
#include <Process/TimeValue.hpp>

#include <Magnetism/MagneticInfo.hpp>

#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <QObject>
#include <QPointer>

#include <score_lib_process_export.h>

#include <utility>
#include <vector>

namespace Process
{
class ProcessModel;

class SCORE_LIB_PROCESS_EXPORT MagnetismAdjuster final
    : public QObject
    , public score::InterfaceListBase
{
public:
  MagnetismAdjuster() noexcept;
  ~MagnetismAdjuster() noexcept;

  //! Nothing attracts while Ctrl is held.
  MagneticInfo getPosition(const QObject* obj, TimeVal original) noexcept;
  //! The same whatever the keys held, for a gesture that uses Ctrl.
  MagneticInfo closestPosition(const QObject* obj, TimeVal original) noexcept;

  //! getPosition() for what the mouse holds: while something attracts it, a dashed line
  //! over the timeline says where, until the button is released.
  MagneticInfo follow(const QObject* obj, TimeVal original) noexcept;
  //! The line alone, for a gesture that went elsewhere than what it was told.
  void showLine(const QObject* obj, const MagneticInfo& at) noexcept;

  //! Off, nothing attracts, whichever of the two is asked
  void setEnabled(bool enabled) noexcept { m_enabled = enabled; }
  [[nodiscard]] bool enabled() const noexcept { return m_enabled; }

  // Shortcut for some classes : the API to implement must look like
  // Position magneticPosition(Position
  template <typename T>
  void registerHandler(T& context) noexcept
  {
    MagnetismLine line;
    if constexpr(requires(const QObject* obj) { context.showMagnetism(obj, MagneticInfo{}); })
      line = [&context](const QObject* obj, const MagneticInfo& at) {
        context.showMagnetism(obj, at);
      };
    registerHandler(&context, [&context](const QObject* obj, TimeVal t) {
      return context.magneticPosition(obj, t);
    }, std::move(line));
  }
  void
  registerHandler(QObject* context, MagnetismHandler h, MagnetismLine line = {}) noexcept;
  void unregisterHandler(QObject* context) noexcept;

  static score::InterfaceKey static_interfaceKey() noexcept;
  score::InterfaceKey interfaceKey() const noexcept override;

private:
  void insert(std::unique_ptr<score::InterfaceBase>) override;
  void optimize() noexcept override;

  struct Handler
  {
    QPointer<QObject> context;
    MagnetismHandler position;
    MagnetismLine line;
  };
  std::vector<Handler> m_handlers;
  bool m_enabled{true};
};

}
