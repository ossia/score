#pragma once
#include <Process/ExecutionContext.hpp>

#include <ossia/editor/scenario/clip.hpp>

#include <QObject>
#include <QPointer>

#include <functional>
#include <memory>

namespace Execution
{
class EventComponent;
class TimeSyncComponent;
}

namespace Clips
{
class ClipModel;
/**
 * @brief Executes the conditions and the triggers at the ends of a clip.
 *
 * They are apart from its nodes, as a track decides for a clip which has none.
 * On the UI thread.
 */
class EndsComponent final : public QObject
{
public:
  //! `changed` is called when what holds the clip has to know of them again.
  EndsComponent(
      const ClipModel& clip, const Execution::Context& ctx,
      std::function<void()> changed);
  ~EndsComponent() override;

  //! Null as long as the clip had no condition and no trigger
  [[nodiscard]] const std::shared_ptr<ossia::clip_ends>& get() const noexcept
  {
    return m_ends;
  }

  //! How long it plays when its end waits for a trigger. The bounds are those of
  //! its content, moved as its end is by the window.
  void limit(ossia::clip_settings& settings) const;

private:
  void update();
  void changed() const;

  const Execution::Context& m_ctx;
  QPointer<const ClipModel> m_clip;
  std::shared_ptr<ossia::clip_ends> m_ends;
  std::shared_ptr<Execution::EventComponent> m_start;
  std::shared_ptr<Execution::EventComponent> m_end;
  std::shared_ptr<Execution::TimeSyncComponent> m_startSync;
  std::shared_ptr<Execution::TimeSyncComponent> m_endSync;
  std::function<void()> m_changed;
};
}
