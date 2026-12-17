#pragma once
#include <Process/Dataflow/Port.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <Dataset/Commands/CommandFactory.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Serialization.hpp>

PROPERTY_COMMAND_T(Dataset, SetSource, ProcessModel::p_source, "Set data file")
PROPERTY_COMMAND_T(Dataset, SetRecipe, ProcessModel::p_recipe, "Set import settings")
PROPERTY_COMMAND_T(Dataset, SetTiming, ProcessModel::p_timing, "Set data timing")
PROPERTY_COMMAND_T(
    Dataset, SetInterpolation, ProcessModel::p_interpolation, "Set interpolation")
PROPERTY_COMMAND_T(Dataset, SetRange, ProcessModel::p_range, "Set row range")
PROPERTY_COMMAND_T(
    Dataset, SetMaxEventsPerTick, ProcessModel::p_maxEventsPerTick,
    "Set maximum events per tick")

SCORE_COMMAND_DECL_T(Dataset::SetSource)
SCORE_COMMAND_DECL_T(Dataset::SetRecipe)
SCORE_COMMAND_DECL_T(Dataset::SetTiming)
SCORE_COMMAND_DECL_T(Dataset::SetInterpolation)
SCORE_COMMAND_DECL_T(Dataset::SetRange)
SCORE_COMMAND_DECL_T(Dataset::SetMaxEventsPerTick)

namespace Dataset
{
/**
 * @brief A property that decides the outlets: columns, row output, flags.
 *
 * The cables of the outlets are saved; after the change they come back on the
 * outlets of the same name, and those of an outlet that is gone are removed.
 * Undo gives the outlets and cables as they were.
 */
/**
 * @brief Reference or embed.
 *
 * Referencing an embedded table keeps it here: the file read in its place may
 * differ, and undo gives the embedded table back.
 */
class SCORE_PLUGIN_DATASET_EXPORT SetStorage final : public score::Command
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetStorage, "Set data storage")
public:
  SetStorage(const ProcessModel& p, StorageMode s);
  ~SetStorage() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<ProcessModel> m_path;
  StorageMode m_old{}, m_new{};
  TablePtr m_embedded;
};

//! The automations made from the columns, in their slots, as one step.
class ConvertToAutomationsMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      Dataset::CommandFactoryName(), ConvertToAutomationsMacro, "Convert to automations")
};

//! Another file and the recipe its probe suggests, as one step.
class ChangeFile final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), ChangeFile, "Change data file")
};

template <typename Property_T>
class SetOutletProperty : public score::Command
{
public:
  using param_type = typename Property_T::param_type;

  SetOutletProperty() = default;
  SetOutletProperty(
      const ProcessModel& p, param_type v, const score::DocumentContext& ctx)
      : m_path{p}
      , m_old{(p.*Property_T::get)()}
      , m_new{std::move(v)}
  {
    QObjectList objs;
    objs.reserve(p.outlets().size());
    m_outlets.reserve(p.outlets().size());
    for(auto* port : p.outlets())
    {
      objs.push_back(port);
      m_outlets.push_back({port->name(), port->type(), port->saveData()});
    }
    m_cables = Dataflow::saveCables(objs, ctx);
  }

  void undo(const score::DocumentContext& ctx) const final override
  {
    apply(m_old, ctx);
  }
  void redo(const score::DocumentContext& ctx) const final override
  {
    apply(m_new, ctx);
  }

private:
  void apply(const param_type& v, const score::DocumentContext& ctx) const
  {
    Dataflow::removeCables(m_cables, ctx);
    auto& p = m_path.find(ctx);
    (p.*Property_T::set)(v);
    auto cables = Dataflow::reloadPortsInNewProcess(
        {}, m_outlets, m_cables, p, Process::PortLoadDataFlags{}, ctx, {}, {});
    p.outletsChanged();
    Dataflow::notifyAddedCables(cables, ctx);
  }

  void serializeImpl(DataStreamInput& s) const final override
  {
    s << m_path << m_old << m_new << m_outlets << m_cables;
  }
  void deserializeImpl(DataStreamOutput& s) final override
  {
    s >> m_path >> m_old >> m_new >> m_outlets >> m_cables;
  }

  Path<ProcessModel> m_path;
  param_type m_old, m_new;
  std::vector<Dataflow::SavedPort> m_outlets;
  Dataflow::SerializedCables m_cables;
};

class SetSelectedColumns final : public SetOutletProperty<ProcessModel::p_selectedColumns>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetSelectedColumns, "Select columns")
public:
  using SetOutletProperty::SetOutletProperty;
};

class SetRowOutput final : public SetOutletProperty<ProcessModel::p_rowOutput>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetRowOutput, "Set row outlet")
public:
  using SetOutletProperty::SetOutletProperty;
};

class SetMissing final : public SetOutletProperty<ProcessModel::p_missing>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetMissing, "Set missing values")
public:
  using SetOutletProperty::SetOutletProperty;
};
}
