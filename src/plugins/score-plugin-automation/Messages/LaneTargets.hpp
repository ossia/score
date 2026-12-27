#pragma once
#include <Process/Scene/Scene.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <Messages/MessagesModel.hpp>

#include <score_plugin_automation_export.h>

#include <QObject>
#include <QPointer>

#include <memory>
#include <optional>
#include <vector>

#include <verdigris>

namespace Messages
{
//! The scenes that an address launches, if it does and there are some
SCORE_PLUGIN_AUTOMATION_EXPORT const Process::SceneSettings*
launchedScenes(const State::AddressAccessor& addr, const score::DocumentContext& ctx);

//! What the document has at the addresses of the lanes, as it is now
class SCORE_PLUGIN_AUTOMATION_EXPORT LaneTargets final : public QObject
{
  W_OBJECT(LaneTargets)
public:
  LaneTargets(
      const ProcessModel& model, const score::DocumentContext& ctx, QObject* parent);
  ~LaneTargets() override;

  //! Lanes by place. Whether its messages go nowhere, and why
  bool isMissing(int lane) const noexcept;
  QString problem(int lane) const;
  //! Same for a message: also when there is no such scene
  bool isMissing(int lane, const ossia::value& v) const noexcept;
  QString problem(int lane, const ossia::value& v) const;

  //! What a message launches. Not to be kept.
  const Process::Scene* scene(int lane, const ossia::value& v) const noexcept;

  void changed() E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, changed)

private:
  void refresh();
  void readScenes();

  struct Target
  {
    std::optional<Process::SceneSettings> scenes;
    QPointer<QObject> holder;
    LocalTree::AddressStatus status{};
  };
  const ProcessModel& m_model;
  const score::DocumentContext& m_context;
  std::vector<Target> m_targets;
  //! Receives the changes of the holders there are
  std::unique_ptr<QObject> m_holders;
};
}
