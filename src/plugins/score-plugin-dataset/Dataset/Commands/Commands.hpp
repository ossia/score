#pragma once
#include <Process/Dataflow/Port.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <Dataset/Commands/CommandFactory.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Serialization.hpp>
#include <Dataset/TableEdit.hpp>

#include <functional>
#include <optional>
#include <string>

namespace score
{
class CommandStackFacade;
}

PROPERTY_COMMAND_T(Dataset, SetSource, ProcessModel::p_source, "Set data file")
PROPERTY_COMMAND_T(Dataset, SetRecipe, ProcessModel::p_recipe, "Set import settings")
PROPERTY_COMMAND_T(Dataset, SetTiming, ProcessModel::p_timing, "Set data timing")
PROPERTY_COMMAND_T(
    Dataset, SetInterpolation, ProcessModel::p_interpolation, "Set interpolation")
PROPERTY_COMMAND_T(Dataset, SetRange, ProcessModel::p_range, "Set row range")
PROPERTY_COMMAND_T(
    Dataset, SetMaxEventsPerTick, ProcessModel::p_maxEventsPerTick,
    "Set maximum events per tick")

PROPERTY_COMMAND_T(Dataset, SetViewMode, ProcessModel::p_viewMode, "Show data as")
PROPERTY_COMMAND_T(
    Dataset, SetStripDelta, ProcessModel::p_stripDelta, "Show changes in the strip")

SCORE_COMMAND_DECL_T(Dataset::SetSource)
SCORE_COMMAND_DECL_T(Dataset::SetRecipe)
SCORE_COMMAND_DECL_T(Dataset::SetTiming)
SCORE_COMMAND_DECL_T(Dataset::SetInterpolation)
SCORE_COMMAND_DECL_T(Dataset::SetRange)
SCORE_COMMAND_DECL_T(Dataset::SetMaxEventsPerTick)
SCORE_COMMAND_DECL_T(Dataset::SetViewMode)
SCORE_COMMAND_DECL_T(Dataset::SetStripDelta)

namespace Dataset
{
/**
 * @brief Reference or embed.
 *
 * The user only ever embeds: going back to the file is undo. Referencing is
 * part of choosing another file (ChangeFile).
 *
 * Keeps the table embedded: undone or redone, that table is embedded again,
 * whatever was read meanwhile. Referencing an embedded table keeps it here:
 * the file read in its place may differ, and undo gives the embedded table
 * back.
 */
class SCORE_PLUGIN_DATASET_EXPORT SetStorage final : public score::Command
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetStorage, "Embed data")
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

/**
 * @brief How the data is shown, as one step: the mode, and for Strip its
 * values or their changes.
 */
class SCORE_PLUGIN_DATASET_EXPORT SetReading final : public score::Command
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetReading, "Show data as")
public:
  SetReading(const ProcessModel& p, Reading r);
  ~SetReading() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<ProcessModel> m_path;
  Reading m_old, m_new;
};

/**
 * @brief Cells of an embedded table changed: one, or a range of them (a
 * paste, a fill, a delete).
 *
 * Keeps the cells of the columns touched before and after, not the tables:
 * each way makes a new table from the one there, with those cells, so undo
 * gives them back bit for bit. Only the blocks of those columns are copied.
 */
class SCORE_PLUGIN_DATASET_EXPORT EditCell final : public score::Command
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), EditCell, "Edit cells")
public:
  EditCell(const ProcessModel& p, int64_t row, int column, Cell value);
  //! The cells of `cells` become those of the table.
  EditCell(const ProcessModel& p, CellRange cells);
  ~EditCell() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void apply(const CellRange& c, const score::DocumentContext& ctx) const;
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<ProcessModel> m_path;
  CellRange m_old, m_new;
};

//! A referenced table embedded, then its cells edited: one step.
class EmbedAndEditCells final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), EmbedAndEditCells, "Edit cells")
};

/**
 * @brief Submits the edit of `cells` as one step.
 *
 * A streamed table is not edited. A referenced one is embedded first, in the
 * same step, when `confirmEmbed` agrees and the table is still the one the
 * cells were taken from. Empty when done, else why it was not.
 */
SCORE_PLUGIN_DATASET_EXPORT
QString submitCells(
    const ProcessModel& p, const score::CommandStackFacade& stack, CellRange cells,
    const std::function<bool()>& confirmEmbed);

//! Why the cells of a streamed table cannot be edited.
SCORE_PLUGIN_DATASET_EXPORT
QString streamedReadOnlyText();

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

/**
 * @brief A property that decides the outlets: columns, row output, flags.
 *
 * The cables of the outlets are saved; after the change they come back on the
 * outlets of the same name, and those of an outlet that is gone are removed.
 * The outlets are notified once, at the end. Undo gives the outlets and
 * cables as they were.
 */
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
    ossia::small_vector<Process::Cable*, 4> cables;
    {
      ProcessModel::OutletChanges once{p};
      (p.*Property_T::set)(v);
      cables = Dataflow::reloadPortsInNewProcess(
          {}, m_outlets, m_cables, p, Process::PortLoadDataFlags{}, ctx, {}, {});
    }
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

//! Keeps the columns by name: undone or redone after the file was read
//! again, it selects the same columns wherever they went.
class SetSelectedColumns final : public SetOutletProperty<ProcessModel::p_selection>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetSelectedColumns, "Select columns")
public:
  using SetOutletProperty::SetOutletProperty;
  //! The columns at these indices of the process's table.
  SetSelectedColumns(
      const ProcessModel& p, const std::vector<int>& columns,
      const score::DocumentContext& ctx)
      : SetOutletProperty{p, p.selectionOf(columns), ctx}
  {
  }
};

class SetRowOutput final : public SetOutletProperty<ProcessModel::p_rowOutput>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetRowOutput, "Set row outlet")
public:
  using SetOutletProperty::SetOutletProperty;
};

//! Columns played as one vector, or no longer.
class SetGroups final : public SetOutletProperty<ProcessModel::p_groups>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetGroups, "Group columns")
public:
  using SetOutletProperty::SetOutletProperty;
};

class SetTimeOutput final : public SetOutletProperty<ProcessModel::p_timeOutput>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetTimeOutput, "Set time outlet")
public:
  using SetOutletProperty::SetOutletProperty;
};

class SetRowIndexOutput final : public SetOutletProperty<ProcessModel::p_rowIndexOutput>
{
  SCORE_COMMAND_DECL(
      Dataset::CommandFactoryName(), SetRowIndexOutput, "Set index outlet")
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
