#pragma once
#include <Process/LayerPresenter.hpp>

#include <Messages/MessagesDialog.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Messages/MessagesModel.hpp>

#include <score_plugin_automation_export.h>

#include <functional>
#include <optional>

namespace Messages
{
class View;
class LaneTargets;
class SCORE_PLUGIN_AUTOMATION_EXPORT Presenter final : public Process::LayerPresenter
{
public:
  Presenter(
      const ProcessModel& model, View* view, const Process::Context& ctx,
      QObject* parent);
  ~Presenter() override;

  const ProcessModel& model() const noexcept
  {
    return static_cast<const ProcessModel&>(m_process);
  }
  View& view() const noexcept { return *m_view; }

  //! Asks for a message: nothing when the edit is given up
  std::function<std::optional<MessageForm>(const MessageForm&, QPoint)> ask;

  void setWidth(qreal width, qreal defaultWidth) override;
  bool goesOnAfterEnd() const noexcept override { return true; }
  void setHeight(qreal height) override;
  void putToFront() override;
  void putBehind() override;
  void on_zoomRatioChanged(ZoomRatio) override;
  void parentGeometryChanged() override;
  double minimumAloneHeight() const override;

  void fillContextMenu(
      QMenu&, QPoint pos, QPointF scenepos,
      const Process::LayerContextMenuManager&) override;

  bool copy() override;
  bool cut() override;
  bool paste() override;
  bool remove() override;
  bool selectAll() override;
  bool deselectAll() override;

  //! Puts what the drag or clipboard holds at a date
  bool insert(const QMimeData& mime, TimeVal date);
  //! The message under a point is edited, or one is added there: to its lane,
  //! or to an address to be chosen
  void activate(QPointF pos, QPoint screenPos);
  //! The values the explorer's selection has now
  void snapshot(TimeVal date);

private:
  bool submit(Change c);
  //! Same, and the status bar says how many messages are gone besides the
  //! `moved` ones
  bool submitOver(Change c, std::size_t moved = 0);
  void on_drop(QPointF pos, const QMimeData& mime);
  TimeVal snapped(TimeVal t, bool follows = false) const;
  //! The value an address holds at a date, for a new one there
  ossia::value valueAt(const Lane& lane, TimeVal date) const;
  void fillLaneMenu(QMenu& menu, const Lane& lane, TimeVal date);
  void importTake(const State::AddressAccessor& addr, const QString& file, TimeVal date);

  View* m_view{};
  LaneTargets* m_targets{};
  //! Where the mouse was last pressed: where a paste goes
  TimeVal m_cursor{};
};
}
