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

PROPERTY_COMMAND_T(Dataset, SetTiming, ProcessModel::p_timing, "Set data timing")
PROPERTY_COMMAND_T(Dataset, SetTimeScale, ProcessModel::p_timeScale, "Set time scale")
PROPERTY_COMMAND_T(
    Dataset, SetInterpolation, ProcessModel::p_interpolation, "Set interpolation")
PROPERTY_COMMAND_T(Dataset, SetRange, ProcessModel::p_range, "Set row range")
PROPERTY_COMMAND_T(
    Dataset, SetMaxEventsPerTick, ProcessModel::p_maxEventsPerTick,
    "Set maximum events per tick")

PROPERTY_COMMAND_T(Dataset, SetViewMode, ProcessModel::p_viewMode, "Show data as")
PROPERTY_COMMAND_T(
    Dataset, SetStripDelta, ProcessModel::p_stripDelta, "Show changes in the strip")

SCORE_COMMAND_DECL_T(Dataset::SetTiming)
SCORE_COMMAND_DECL_T(Dataset::SetTimeScale)
SCORE_COMMAND_DECL_T(Dataset::SetInterpolation)
SCORE_COMMAND_DECL_T(Dataset::SetRange)
SCORE_COMMAND_DECL_T(Dataset::SetMaxEventsPerTick)
SCORE_COMMAND_DECL_T(Dataset::SetViewMode)
SCORE_COMMAND_DECL_T(Dataset::SetStripDelta)

namespace Dataset
{
inline void writeOutlets(DataStreamInput& s, const SavedOutlets& o)
{
  s << o.ports << o.ids << o.descriptions << o.units << o.cables << o.columns
    << o.columnsKnown;
}
inline void readOutlets(DataStreamOutput& s, SavedOutlets& o)
{
  s >> o.ports >> o.ids >> o.descriptions >> o.units >> o.cables >> o.columns
      >> o.columnsKnown;
}

/**
 * @brief Undoes a change of @p p made by @p set: the outlets and their cables
 * are given back as @p saved has them, at both ends, at once.
 *
 * As Scenario::EditScript does for a script: the cables there are removed,
 * the change set back, the ports made again with their saved data, and the
 * saved cables restored on them.
 */
template <typename F>
void restoreOutletsAndCables(
    ProcessModel& p, const SavedOutlets& saved, const score::DocumentContext& ctx,
    F&& set)
{
  ossia::small_vector<Process::Cable*, 4> cables;
  {
    ProcessModel::OutletChanges once{p};
    QObjectList objs;
    objs.reserve(p.outlets().size());
    for(auto* o : p.outlets())
      objs.push_back(o);
    Dataflow::removeCables(Dataflow::saveCables(objs, ctx), ctx);
    set();
    p.restoreOutlets(saved);
    cables = Dataflow::restoreCablesWithoutTouchingPorts(
        Dataflow::retargetCablesToPorts(saved.cables, p, ctx), ctx);
    Dataflow::reattachCablesToPorts(cables, ctx);
  }
  Dataflow::notifyAddedCables(cables, ctx);
}

//! The columns of a file read in a step, when known before it (readColumns()
//! on a worker): nullopt inside when it is not read or cannot be. The step
//! reads them itself when not given.
using ColumnsRead = std::optional<std::optional<ColumnList>>;
inline ColumnsRead columnsRead(const std::optional<ColumnList>& c)
{
  return ColumnsRead{std::in_place, c};
}

//! The columns of the file @p p reads with @p source and @p r, when it is
//! read (linked): from a bounded read on this thread. nullopt otherwise.
SCORE_PLUGIN_DATASET_EXPORT
std::optional<ColumnList>
columnsToRead(const ProcessModel& p, const QString& source, const Recipe& r);

/**
 * @brief A property that makes the file be read again: the file, how it is
 * read.
 *
 * Made with the columns the file then has: the outlets of those columns are
 * planned then, and both ways the outlets and cables of that side come back
 * at once (restoreOutletsAndCables), whatever is read meanwhile. The read
 * only gives the data; one of other columns changes no outlet
 * (ProcessModel::expectedColumns()).
 */
template <typename Property_T>
class SetReadProperty : public score::Command
{
public:
  using param_type = typename Property_T::param_type;

  SetReadProperty() = default;
  //! @p columns: those of the file read after it; nullopt: not known, the
  //! outlets stay.
  SetReadProperty(
      const ProcessModel& p, param_type v, const std::optional<ColumnList>& columns)
      : m_path{p}
      , m_old{(p.*Property_T::get)()}
      , m_new{std::move(v)}
      , m_outlets{p.saveOutlets()}
      , m_next{columns ? p.planOutlets(*columns) : keep(m_outlets)}
  {
  }
  //! @p next: the outlets after it, planned (ProcessModel::planOutlets())
  SetReadProperty(const ProcessModel& p, param_type v, SavedOutlets next)
      : m_path{p}
      , m_old{(p.*Property_T::get)()}
      , m_new{std::move(v)}
      , m_outlets{p.saveOutlets()}
      , m_next{std::move(next)}
  {
  }

  void undo(const score::DocumentContext& ctx) const final override
  {
    auto& p = m_path.find(ctx);
    restoreOutletsAndCables(p, m_outlets, ctx, [&] { (p.*Property_T::set)(m_old); });
  }
  void redo(const score::DocumentContext& ctx) const final override
  {
    auto& p = m_path.find(ctx);
    restoreOutletsAndCables(p, m_next, ctx, [&] { (p.*Property_T::set)(m_new); });
  }

private:
  //! The outlets as they are, of the columns there, now said
  static SavedOutlets keep(SavedOutlets o)
  {
    o.columnsKnown = true;
    return o;
  }
  void serializeImpl(DataStreamInput& s) const final override
  {
    s << m_path << m_old << m_new;
    writeOutlets(s, m_outlets);
    writeOutlets(s, m_next);
  }
  void deserializeImpl(DataStreamOutput& s) final override
  {
    s >> m_path >> m_old >> m_new;
    readOutlets(s, m_outlets);
    readOutlets(s, m_next);
  }

  Path<ProcessModel> m_path;
  param_type m_old, m_new;
  //! Before, and after
  SavedOutlets m_outlets, m_next;
};

class SCORE_PLUGIN_DATASET_EXPORT SetSource final
    : public SetReadProperty<ProcessModel::p_source>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetSource, "Set data file")
public:
  using SetReadProperty::SetReadProperty;
  //! The columns read now, on this thread (columnsToRead())
  SetSource(const ProcessModel& p, const QString& s)
      : SetReadProperty{p, s, columnsToRead(p, s, p.recipe())}
  {
  }
};

class SCORE_PLUGIN_DATASET_EXPORT SetRecipe final
    : public SetReadProperty<ProcessModel::p_recipe>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetRecipe, "Set import settings")
public:
  using SetReadProperty::SetReadProperty;
  //! The columns read now, on this thread (columnsToRead())
  SetRecipe(const ProcessModel& p, const Recipe& r)
      : SetReadProperty{p, r, columnsToRead(p, p.source(), r)}
  {
  }
};

/**
 * @brief The outlets made of the columns of the file as last read
 * (ProcessModel::changedColumns()): the outlets of columns it no longer has
 * go, with their cables; those of its new columns come.
 */
class SCORE_PLUGIN_DATASET_EXPORT UpdateColumns final : public score::Command
{
  SCORE_COMMAND_DECL(
      Dataset::CommandFactoryName(), UpdateColumns, "Update outlets to the file")
public:
  UpdateColumns(const ProcessModel& p, const ColumnList& columns);
  ~UpdateColumns() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<ProcessModel> m_path;
  SavedOutlets m_old, m_new;
};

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
  //! Embeds the table of the read in flight, once read: another file chosen
  //! for an embedded process, embedded too. Redone, the file is read again.
  struct TableBeingRead
  {
  };
  SetStorage(const ProcessModel& p, TableBeingRead);
  //! Links the file and reads it again, the table embedded there or not: the
  //! file of an embedded process chosen again, maybe read otherwise.
  struct ReadAgain
  {
  };
  SetStorage(const ProcessModel& p, ReadAgain);
  ~SetStorage() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<ProcessModel> m_path;
  StorageMode m_old{}, m_new{};
  //! For TableBeingRead, the table read, once undone
  mutable TablePtr m_embedded;
  //! The outlets before: another table embedded can change them
  SavedOutlets m_outlets;
  bool m_beingRead{};
  bool m_readAgain{};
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
 * @brief How the editor shows the data, as one step: Curves, Strip or Strip
 * Δ, apart from the layer's reading.
 */
class SCORE_PLUGIN_DATASET_EXPORT SetEditorReading final : public score::Command
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetEditorReading, "Show data in the editor as")
public:
  SetEditorReading(const ProcessModel& p, Reading r);
  ~SetEditorReading() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<ProcessModel> m_path;
  Reading m_old, m_new;
};

/**
 * @brief The unit of a column, given here over the one it was read with:
 * its outlet declares it and converts to the unit of what it is sent to.
 */
class SCORE_PLUGIN_DATASET_EXPORT SetColumnUnit final : public score::Command
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetColumnUnit, "Set column unit")
public:
  //! `unit` empty: the column has no unit; nullopt: the one it was read with
  SetColumnUnit(
      const ProcessModel& p, const std::string& column, std::optional<std::string> unit);
  ~SetColumnUnit() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

private:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

  Path<ProcessModel> m_path;
  ProcessModel::ColumnUnits m_old, m_new;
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

//! Another table of the same file (sheet, dataset, variable) as one step:
//! the recipe, and all its columns when some were chosen, as those were the
//! other table's.
class ChangeTable final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), ChangeTable, "Choose table")
};

//! Submits ChangeTable: @p p reads @p r, whose part differs. @p columns:
//! those of the file read with @p r (readColumns()); not given, read now.
SCORE_PLUGIN_DATASET_EXPORT
void changeTable(
    const ProcessModel& p, const score::DocumentContext& ctx, const Recipe& r,
    const ColumnsRead& columns = std::nullopt);

//! The order of the rows (RowOrder) as one step: the recipe, and under
//! RowNumber the time column among the columns chosen when they are chosen
//! one by one.
class ChangeRowOrder final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), ChangeRowOrder, "Set row order")
};

//! The recipe of @p p with the rows in @p order
SCORE_PLUGIN_DATASET_EXPORT
Recipe withRowOrder(const ProcessModel& p, RowOrder order);

//! Submits ChangeRowOrder for @p order. @p timeColumnName: the name of the
//! time column of the file, which a selection of columns gets under RowNumber;
//! empty when not known. @p columns: those of the file read in that order
//! (withRowOrder()); not given, read now.
SCORE_PLUGIN_DATASET_EXPORT
void changeRowOrder(
    const ProcessModel& p, const score::DocumentContext& ctx, RowOrder order,
    const std::string& timeColumnName,
    const ColumnsRead& columns = std::nullopt);

//! Another file for @p p, read with @p r, as one ChangeFile step: with
//! @p groups in place of the process's when given, and so @p scale,
//! @p interpolation and the rows @p range (those of an import dialog). An embedded process embeds
//! the new file too when @p embed, else it is linked; a linked one stays
//! linked. @p columns: those of the file read with @p r (readColumns());
//! not given, read now.
SCORE_PLUGIN_DATASET_EXPORT
void changeFile(
    const ProcessModel& p, const score::DocumentContext& ctx, const QString& source,
    const Recipe& r, bool embed, const ColumnGroups* groups = nullptr,
    const TimeScale* scale = nullptr, const Interpolation* interpolation = nullptr,
    const RowRange* range = nullptr,
    const ColumnsRead& columns = std::nullopt);

/**
 * @brief A property that decides the outlets: columns, row output, flags.
 *
 * The cables of the outlets are saved; after the change they come back on the
 * outlets of the same name and kind (else of the same id: a column renamed),
 * and those of an outlet that is gone are removed. The outlets are notified
 * once, at the end. Undo gives the outlets and cables as they were.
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
      , m_saved{p.saveOutlets()}
  {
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
    Dataflow::removeCables(m_saved.cables, ctx);
    auto& p = m_path.find(ctx);
    ossia::small_vector<Process::Cable*, 4> cables;
    {
      ProcessModel::OutletChanges once{p};
      (p.*Property_T::set)(v);
      loadOutlets(p);
      cables = Dataflow::restoreCablesWithoutTouchingPorts(
          Dataflow::retargetCablesToPorts(m_saved.cables, p, ctx), ctx);
      Dataflow::reattachCablesToPorts(cables, ctx);
    }
    Dataflow::notifyAddedCables(cables, ctx);
  }

  //! Each outlet gets the saved port of its name and kind, else of its id,
  //! as ProcessModel matches them.
  void loadOutlets(ProcessModel& p) const
  {
    const auto& outs = p.outlets();
    const auto& saved = m_saved.ports;
    const auto& ids = m_saved.ids;
    std::vector<int> from(outs.size(), -1);
    std::vector<bool> taken(saved.size());
    const auto match = [&](auto&& same) {
      for(std::size_t i = 0; i < outs.size(); i++)
        for(std::size_t j = 0; j < saved.size() && from[i] < 0; j++)
          if(!taken[j] && saved[j].type == outs[i]->type() && same(i, j))
          {
            from[i] = int(j);
            taken[j] = true;
          }
    };
    // GPU outlets by id only: their names are the user's, and two of them
    // can swap names
    match([&](std::size_t i, std::size_t j) {
      const int id = outs[i]->id().val();
      return !ProcessModel::isGpuOutlet(id) && saved[j].name == outs[i]->name()
             && j < ids.size()
             && ProcessModel::outletKind(ids[j]) == ProcessModel::outletKind(id);
    });
    match([&](std::size_t i, std::size_t j) {
      return j < ids.size() && ids[j] == outs[i]->id().val();
    });
    for(std::size_t i = 0; i < outs.size(); i++)
      if(from[i] >= 0)
        outs[i]->loadData(saved[from[i]].data, Process::PortLoadDataFlags{});
  }

  void serializeImpl(DataStreamInput& s) const final override
  {
    s << m_path << m_old << m_new;
    writeOutlets(s, m_saved);
  }
  void deserializeImpl(DataStreamOutput& s) final override
  {
    s >> m_path >> m_old >> m_new;
    readOutlets(s, m_saved);
  }

  Path<ProcessModel> m_path;
  param_type m_old, m_new;
  //! The outlets before, with their cables
  SavedOutlets m_saved;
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

//! The GPU outputs: their outlets, fields, packing and extent. The whole
//! list, one gesture at a time.
class SetGpuOutputs final : public SetOutletProperty<ProcessModel::p_gpuOutputs>
{
  SCORE_COMMAND_DECL(Dataset::CommandFactoryName(), SetGpuOutputs, "Set GPU outputs")
public:
  using SetOutletProperty::SetOutletProperty;
};
}
