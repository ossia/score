#pragma once
#include <Process/ExecutionContext.hpp>

#include <Clips/ClipModel.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/scenario/clip.hpp>

#include <QObject>
#include <QPointer>

#include <score_plugin_clips_export.h>

#include <functional>
#include <memory>
#include <verdigris>

namespace Execution
{
class IntervalComponent;
class StateComponent;
}

namespace Clips
{
class FadeComponent;
/**
 * @brief Executes one clip.
 *
 * Whatever places clips owns one of these per clip which can play, on the UI
 * thread:
 *
 * - the constructor makes the nodes of the content and of the states at its
 *   ends. ossiaClip() is then to be played, on the audio thread, by an
 *   ossia::track or as the process of an ossia::time_interval;
 * - setOutput() gives the node which gets what leaves the content, and where the
 *   content stands among the others there, from bottom to top;
 * - the settings of the model are followed only by pushSettings() (whatever
 *   plays the clip may have its own idea of when they apply), what is inside of
 *   the content always is;
 * - cleanup() is required before the destruction, once a command which makes
 *   sure that nothing on the audio thread plays the clip anymore was queued.
 */
class SCORE_PLUGIN_CLIPS_EXPORT ClipComponent final : public QObject
{
  W_OBJECT(ClipComponent)
public:
  ClipComponent(ClipModel& model, const Execution::Context& ctx, QObject* parent);
  ~ClipComponent() override;

  [[nodiscard]] const std::shared_ptr<ossia::clip>& ossiaClip() const noexcept
  {
    return m_clip;
  }
  [[nodiscard]] const std::shared_ptr<Execution::IntervalComponent>&
  content() const noexcept
  {
    return m_interval;
  }

  void setOutput(const ossia::node_ptr& node, int32_t order = 0);

  //! The clip is about to be played from this date in its window: see
  //! ProcessComponent::aboutToSeek.
  void aboutToEnter(ossia::time_value date);
  //! Whether what it plays from there on is loaded
  [[nodiscard]] bool isLoaded(ossia::time_value date) const;
  //! Where the content is then, from the start of what it holds.
  [[nodiscard]] static ossia::time_value contentDate(
      const ClipModel& clip, ossia::time_value date, const Execution::Context& ctx);

  //! What plays the clip can itself cut a tick in that many parts: see
  //! ProcessComponent::reserveRequests. Those of its loop come on top.
  void reserveRequests(std::size_t count);

  [[nodiscard]] static ossia::clip_settings
  convert(const ClipSettings& s, const Execution::Context& ctx);
  //! Gives the clip the settings of the model.
  void pushSettings();
  //! What the gain of the clip is multiplied by where it plays
  void setOuterGain(double gain);
  //! It is played as if it was heard, and nothing leaves it.
  void setMuted(bool muted);

  using Opacity = ossia::nodes::graphics_opacity;
  //! What draws the textures of the clip, null when it draws them as they are.
  [[nodiscard]] const std::shared_ptr<Opacity>& opacity() const noexcept
  {
    return m_opacity;
  }
  //! Called when there is another one.
  std::function<void()> opacityChanged;
  //! Whether setAbove will be given some.
  void setMixing(bool mixes);
  //! The clips above this one that it crossfades with.
  void setAbove(const Opacity::above_t& above);

  //! The transport stopped.
  void stop();
  void cleanup();

private:
  //! Of an interval, with those of all that it is in. A tempo is absolute: what
  //! is around it does not count.
  [[nodiscard]] static double
  playedSpeed(const Scenario::IntervalModel* itv, const Execution::Context& ctx);
  void reservePasses();
  //! The cables of what the clip holds, when it comes or goes while playing
  void connectCables(bool connected);
  //! The only place where the content is connected to what plays it.
  void connectOutput(bool propagate);
  //! The textures only go through one more pass when the clip fades, or when its
  //! gain is less than one.
  void updateOpacity();
  void setOpacity(std::shared_ptr<Opacity> opacity);

  const Execution::Context& m_ctx;
  QPointer<ClipModel> m_model;
  std::shared_ptr<ossia::clip> m_clip;
  std::shared_ptr<Execution::IntervalComponent> m_interval;
  std::shared_ptr<Execution::StateComponent> m_startState;
  std::shared_ptr<Execution::StateComponent> m_endState;
  std::unique_ptr<FadeComponent> m_fade;
  std::shared_ptr<Opacity> m_opacity;
  Opacity::above_t m_above;
  std::weak_ptr<ossia::graph_node> m_output;
  double m_outerGain{1.};
  std::size_t m_requestsAround{};
  int32_t m_order{};
  bool m_muted{};
  bool m_mixes{};
};
}
