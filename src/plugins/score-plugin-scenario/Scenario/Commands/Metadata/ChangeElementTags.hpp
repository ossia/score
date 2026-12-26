#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/ObjectPath.hpp>

#include <QVariantMap>

#include <score_plugin_scenario_export.h>

namespace score
{
class ModelMetadata;
}
namespace Scenario::Command
{
//! Replaces the tags of any object that carries a ModelMetadata.
class SCORE_PLUGIN_SCENARIO_EXPORT ChangeElementTags final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), ChangeElementTags, "Change tags")
public:
  ChangeElementTags(const QObject& obj, QVariantMap newTags);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

  //! The metadata an object carries as a direct child, or null.
  static score::ModelMetadata* metadataOf(const QObject* obj) noexcept;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  void apply(const score::DocumentContext& ctx, const QVariantMap& tags) const;

  ObjectPath m_path;
  QVariantMap m_old;
  QVariantMap m_new;
};
}
