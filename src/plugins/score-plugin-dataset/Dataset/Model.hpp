#pragma once
#include <Process/Dataflow/CableData.hpp>
#include <Process/Process.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <State/Address.hpp>

#include <score/serialization/VisitorCommon.hpp>

#include <Dataset/WorkerReplies.hpp>
#include <Dataset/GpuOutputs.hpp>
#include <Dataset/Groups.hpp>
#include <Dataset/Metadata.hpp>
#include <Dataset/PlaybackTypes.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Table.hpp>
#include <Dataset/TableEdit.hpp>

#include <score_plugin_dataset_export.h>

#include <ossia/detail/flat_map.hpp>

#include <verdigris>

#include <memory>
#include <optional>
#include <string>

namespace Process
{
class Cable;
class ValueInlet;
struct FloatSlider;
struct IntSpinBox;
struct Toggle;
}

namespace Dataset
{
class StreamWindow;
/**
 * @brief A selected column: by its name, and where it was when chosen.
 *
 * A file read again can gain, lose or reorder columns: the name finds it
 * again. The index serves for a column without a name, and until the table
 * is read.
 */
struct ColumnRef
{
  std::string name;
  int32_t index{-1};
  bool operator==(const ColumnRef&) const noexcept = default;
};
//! Empty: all the columns.
using ColumnSelection = std::vector<ColumnRef>;

/**
 * @brief The outlets of a process as a command saves them, to give them back
 * exactly: in order, each one's port (name, type, cables, address), id,
 * description and unit, the cables of all of them, and the columns they were
 * made for. A port of no saved data is a new one.
 */
struct SavedOutlets
{
  std::vector<Dataflow::SavedPort> ports;
  std::vector<int> ids;
  std::vector<QString> descriptions;
  std::vector<QString> units;
  Dataflow::SerializedCables cables;
  ColumnList columns;
  bool columnsKnown{};
};

//! The columns of the last read that are not those the outlets were made
//! for: those it lacks and those it has besides.
struct ColumnChange
{
  std::vector<std::string> missing, added;
  bool empty() const noexcept { return missing.empty() && added.empty(); }
  bool operator==(const ColumnChange&) const noexcept = default;
};

//! What @p dataNs of data last in score at @p s; at most about 13 years, the
//! longest box (a quarter of ossia::time_value::infinite_min).
SCORE_PLUGIN_DATASET_EXPORT
TimeVal scoreDuration(int64_t dataNs, const TimeScale& s) noexcept;
//! Whether the times @p r reads are dates: they can play on the calendar
SCORE_PLUGIN_DATASET_EXPORT
bool timesAreDates(const Recipe& r) noexcept;

//! The same for the data from the date @p firstNs, @p dataNs long, played on
//! @p c (calendarOf()).
SCORE_PLUGIN_DATASET_EXPORT
TimeVal scoreDuration(int64_t firstNs, int64_t dataNs, Calendar c, const TimeScale& s) noexcept;

class SCORE_PLUGIN_DATASET_EXPORT ProcessModel final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Dataset::ProcessModel)
  W_OBJECT(ProcessModel)

public:
  //! Port ids: the controls, then the extra outlets, then one outlet per
  //! column at columnOutletId(column).
  static constexpr int speedId = 0;
  static constexpr int loopId = 1;
  static constexpr int positionId = 2;
  static constexpr int maxGapId = 3;
  static constexpr int rowOutletId = 900;
  static constexpr int flagsOutletId = 901;
  static constexpr int timeOutletId = 902;
  static constexpr int rowIndexOutletId = 903;
  //! The GPU outlets, last: the other outlets are those of the node, in
  //! their order, and these those of the GPU node, in the order of
  //! gpuOutputs(). An output's outlet has the id of its key.
  static constexpr int gpuOutletId(int key) noexcept { return 910 + key; }
  static constexpr bool isGpuOutlet(int id) noexcept
  {
    return id >= gpuOutletId(0) && id < gpuOutletId(maxGpuOutputs);
  }
  //! Whether this build has the GPU outlets: with the gfx plug-in
  static constexpr bool gpuAvailable() noexcept
  {
#if defined(SCORE_DATASET_GPU)
    return true;
#else
    return false;
#endif
  }
  //! Row, Flags, Time, Index, the GPU outlets: under the lanes, not one of
  //! them
  static constexpr bool isExtraOutlet(int id) noexcept
  {
    return id >= rowOutletId && id < columnOutletId(0);
  }
  static constexpr int columnOutletId(std::size_t column) noexcept
  {
    return 1000 + int(column);
  }
  static constexpr int groupOutletId(std::size_t group) noexcept
  {
    return 500 + int(group);
  }
  static constexpr bool isGroupOutlet(int id) noexcept
  {
    return id >= groupOutletId(0) && id < groupOutletId(maxColumnGroups);
  }
  //! Column outlets are one kind, group outlets another, GPU outlets
  //! another; each other outlet (Row, Time...) is its own. An outlet is
  //! matched by name only with one of its kind: a column named Row is not
  //! the Row outlet. GPU outlets are matched by id only: their names are the
  //! user's.
  static constexpr int outletKind(int id) noexcept
  {
    return id >= columnOutletId(0) ? columnOutletId(0)
           : isGroupOutlet(id)     ? groupOutletId(0)
           : isGpuOutlet(id)       ? gpuOutletId(0)
                                   : id;
  }

  //! What a column outlet plays: one column, or the columns of a group as
  //! one vector.
  struct ColumnOutput
  {
    int id{};
    //! Index in groups(); -1: one column
    int group{-1};
    std::vector<int> columns;
  };

  enum class Status : int8_t
  {
    Empty,
    Loading,
    Ready,
    Error
  };

  ProcessModel(
      const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent);
  ~ProcessModel() override;

  template <typename Impl>
  ProcessModel(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
    addMaxGap();
    init();
  }

  QString prettyName() const noexcept override;

  //! The file of a table the document does not hold (embedsTable()),
  //! relocated through its `source`: the table is read again from where the
  //! file went.
  void mapExternalFiles(Process::ExternalFileMap& map) override;
  //! Whether the document holds the table: embedded, read, not streamed.
  //! Otherwise the document needs the file.
  bool embedsTable() const noexcept;

  const QString& source() const noexcept { return m_source; }
  void setSource(const QString& s);
  const Recipe& recipe() const noexcept { return m_recipe; }
  void setRecipe(const Recipe& r);
  StorageMode storage() const noexcept { return m_storage; }
  void setStorage(StorageMode s);
  //! Embedded, the table being read becoming the one kept when it arrives:
  //! another file embedded as it is read. A plain setStorage() would keep
  //! the table there and drop the read.
  void embedTableBeingRead();
  Timing timing() const noexcept { return m_timing; }
  void setTiming(Timing t);
  //! How long the data lasts in score: the box's length at the drop and
  //! with "Resize the box", and when the rows play under Timing::Internal,
  //! where Speed multiplies it. Not part of the recipe: the file is not read
  //! again.
  const TimeScale& timeScale() const noexcept { return m_timeScale; }
  void setTimeScale(const TimeScale& s);
  //! How the times play: on the calendar when the scale asks for it and the
  //! recipe reads dates (calendarOf())
  Calendar calendar() const noexcept;
  //! What the rows played last in score at timeScale(), from the first to
  //! the last; nullopt without rows.
  std::optional<TimeVal> scaledDuration() const;
  Interpolation interpolation() const noexcept { return m_interpolation; }
  void setInterpolation(Interpolation i);
  MissingPolicy missing() const noexcept { return m_missing; }
  void setMissing(MissingPolicy m);
  const ColumnSelection& selection() const noexcept { return m_selection; }
  void setSelection(const ColumnSelection& s);
  //! The columns of the selection that the table has, by index. Empty with an
  //! empty selection: all of them.
  const std::vector<int>& selectedColumns() const noexcept { return m_selectedColumns; }
  //! Selects the columns at these indices of the current table.
  void setSelectedColumns(const std::vector<int>& c);
  //! The selection of the columns at these indices of the current table.
  ColumnSelection selectionOf(const std::vector<int>& c) const;
  RowOutput rowOutput() const noexcept { return m_rowOutput; }
  void setRowOutput(RowOutput r);
  //! An outlet with the time of the row playing, in this unit
  TimeOutput timeOutput() const noexcept { return m_timeOutput; }
  void setTimeOutput(TimeOutput t);
  //! An outlet with the index of the row playing
  bool rowIndexOutput() const noexcept { return m_rowIndexOutput; }
  void setRowIndexOutput(bool r);
  RowRange range() const noexcept { return m_range; }
  void setRange(RowRange r);
  //! 0: at most one row per sample frame and column.
  int maxEventsPerTick() const noexcept { return m_maxEventsPerTick; }
  void setMaxEventsPerTick(int m);

  //! The columns played, in outlet order: those of a group where the group
  //! is.
  std::vector<int> outputColumns() const;
  //! The outlets of the columns: a group of columns played has one, at its
  //! first column, its other columns none.
  std::vector<ColumnOutput> columnOutputs() const;

  //! Columns played as one vector. A group whose columns are not all there
  //! and played is left out until they are.
  const ColumnGroups& groups() const noexcept { return m_groups; }
  void setGroups(const ColumnGroups& g);

  //! The units given to columns here, by column name, over those the table
  //! was read with (an empty one: no unit). Kept with the document, also for
  //! a referenced file read again.
  using ColumnUnits = ossia::flat_map<std::string, std::string>;
  const ColumnUnits& columnUnits() const noexcept { return m_columnUnits; }
  void setColumnUnits(const ColumnUnits& u);
  //! The unit of a column as the table was read, before columnUnits()
  std::string readUnit(int column) const;
  //! The table with the units its columns were read with: what an embedded
  //! table is saved as, the units given here being saved apart and applied
  //! again on load, so that a column can still go back to its own.
  TablePtr tableAsRead() const;

  //! Buffers and geometries made of columns, an outlet each. Normalised as
  //! normalizeGpuOutputs() says; the outlets are rebuilt only when the
  //! outputs' keys, kinds or names change.
  const GpuOutputs& gpuOutputs() const noexcept { return m_gpuOutputs; }
  void setGpuOutputs(const GpuOutputs& o);

  //! The table; for a streamed file, its columns only, without rows.
  const TablePtr& table() const noexcept { return m_table; }
  //! GUI thread: installs a new table and rebuilds the column outlets.
  //! Outlets of columns still there keep their cables.
  void setTable(TablePtr t);
  //! setTable(), of a table whose units are those it was read with
  //! (tableAsRead()).
  void setTableAsRead(TablePtr t);
  //! The cells of the embedded table become @p c; those of the table being
  //! read, once it is, when it is the one to embed.
  void setCells(const CellRange& c);

  //! A file larger than the memory budget, played from the file: its rows
  //! are read when they play. nullptr when the table is in memory.
  const StreamPtr& stream() const noexcept { return m_stream; }
  //! GUI thread: plays @p s, whose columns become the table's. @p window: a
  //! window of @p s already filled around the first row, else one is made.
  void setStream(StreamPtr s, std::shared_ptr<StreamWindow> window = {});
  //! GUI thread: the window of the stream that the next execution plays
  //! from, filling around the first row of the range since the stream was
  //! opened or the last execution stopped; null when taken or not streamed.
  std::shared_ptr<StreamWindow> takeWindow() const noexcept;
  //! GUI thread: a window for the next execution, if there is none.
  void prepareWindow() const;
  //! The window takeWindow() would give, left in place.
  const std::shared_ptr<StreamWindow>& preparedWindow() const noexcept { return m_window; }
  //! Execution feedback: rows of the stream not loaded when they played.
  int64_t streamMisses() const noexcept { return m_streamMisses; }
  void setStreamMisses(int64_t m);

  Status status() const noexcept { return m_status; }
  //! How much of the read in flight is done, in [0, 1]; -1 when unknown or
  //! none.
  double readProgress() const noexcept;
  const QString& loadError() const noexcept { return m_loadError; }
  //! The read failed because the file is larger than the memory budget and
  //! cannot be played from the file: how much reading it whole would take,
  //! in bytes; 0 otherwise.
  int64_t wholeFileSize() const noexcept { return m_wholeFileSize; }
  //! Reads the file whole, over the memory budget: the user's answer to
  //! wholeFileSize(). Holds for this file until another one is chosen.
  void loadWholeFile();

  //! Reference mode, or embedded without a table yet: reads the file again on
  //! a worker thread. The table is installed with setTable() when it arrives.
  //! A read started before is not installed. Without a file, no table.
  void reload();

  /**
   * @brief The columns the outlets are made for: those of the file when a
   * command chose it, kept with the document.
   *
   * A read that ends with other columns changes no outlet: the table is made
   * of these columns, those the file lacks empty (columnChange()), until a
   * command takes the file's (UpdateColumns).
   */
  const ColumnList& expectedColumns() const noexcept { return m_expected; }
  //! False until a table, a command or the document gave them: the first
  //! read then gives them, with its outlets.
  bool columnsKnown() const noexcept { return m_columnsKnown; }
  //! How the columns of the last read differ from expectedColumns()
  const ColumnChange& columnChange() const noexcept { return m_columnChange; }
  //! The columns of the last read that differ from expectedColumns(), as
  //! read; nullopt when they do not differ.
  std::optional<ColumnList> changedColumns() const;
  //! What columnChange() says, a sentence a line; empty when nothing changed.
  QString columnChangeText() const;

  //! The outlets a command makes for @p columns, with the settings there:
  //! the outlets of the same name and kind (else id) as one there keep its
  //! cables and address, the others are new; the cables of outlets that go
  //! go with them.
  //! @p groups, @p selection: these in place of groups() and selection(),
  //! set in the same step.
  SavedOutlets planOutlets(
      const ColumnList& columns, const ColumnGroups* groups = nullptr,
      const ColumnSelection* selection = nullptr) const;
  //! The columns @p source read with @p r has (readColumns()), read now on
  //! this thread. nullopt when it is not read: embedded, no file, unreadable.
  std::optional<ColumnList> columnsOf(const QString& source, const Recipe& r) const;

  //! The outlets and their cables as they are now. Without a document, no
  //! cables.
  SavedOutlets saveOutlets() const;
  /**
   * @brief The outlets made again as @p o saved them: their ids, names,
   * types, descriptions, units and data (cables, address).
   *
   * What a command undone gives back at once, also when the outlets would
   * come with a file being read again. The cables are the command's: it
   * removes those there before, and puts its own back after. A table being
   * read that these outlets were not made from is not played meanwhile.
   */
  void restoreOutlets(const SavedOutlets& o);

  /**
   * @brief Changes of the outlets notified once, at its end.
   *
   * For a command that rebuilds the outlets and then loads their saved
   * ports and cables: the executor and the views build again once, for
   * all of it, and only if an outlet changed.
   */
  class SCORE_PLUGIN_DATASET_EXPORT OutletChanges
  {
  public:
    explicit OutletChanges(ProcessModel& p) noexcept;
    OutletChanges(const OutletChanges&) = delete;
    OutletChanges& operator=(const OutletChanges&) = delete;
    ~OutletChanges();

  private:
    ProcessModel& m_process;
  };

  //! How the layer and the node show the data.
  ViewMode viewMode() const noexcept { return m_viewMode; }
  void setViewMode(ViewMode m);
  //! Strip: each cell shows the change since the cell before it.
  bool stripDelta() const noexcept { return m_stripDelta; }
  void setStripDelta(bool d);
  //! The editor's reading: Curves, Strip or Strip Δ, its own, not the
  //! layer's. Never Rows: the editor's grid is the rows.
  Reading editorReading() const noexcept { return m_editorReading; }
  void setEditorReading(Reading r);

  //! Execution feedback, neither saved nor undoable: the row playing and
  //! its time in seconds from the first row played; -1 when stopped.
  int64_t playheadRow() const noexcept { return m_playheadRow; }
  double playheadTime() const noexcept { return m_playheadTime; }
  //! The rows of the last tick that played some, [first, last]; -1: none.
  int64_t playedFirst() const noexcept { return m_playedFirst; }
  int64_t playedLast() const noexcept { return m_playedLast; }
  //! The last row that played, kept once stopped; -1 before any.
  int64_t lastPlayedRow() const noexcept { return m_lastPlayedRow; }
  void setPlayhead(
      int64_t row, double time, int64_t playedFirst = -1, int64_t playedLast = -1);

  Process::FloatSlider& speed() const noexcept;
  Process::Toggle& loop() const noexcept;
  Process::ValueInlet& position() const noexcept;
  //! How many missing rows in a row Interpolate crosses; beyond, it holds.
  Process::IntSpinBox& maxGap() const noexcept;

  void sourceChanged(const QString& s)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, sourceChanged, s)
  void recipeChanged(const Dataset::Recipe& r)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, recipeChanged, r)
  void storageChanged(Dataset::StorageMode s)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, storageChanged, s)
  void timingChanged(Dataset::Timing t)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, timingChanged, t)
  void timeScaleChanged(const Dataset::TimeScale& s)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, timeScaleChanged, s)
  void interpolationChanged(Dataset::Interpolation i)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, interpolationChanged, i)
  void missingChanged(Dataset::MissingPolicy m)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, missingChanged, m)
  void selectionChanged(const Dataset::ColumnSelection& s)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, selectionChanged, s)
  void selectedColumnsChanged(const std::vector<int>& c)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, selectedColumnsChanged, c)
  void rowOutputChanged(Dataset::RowOutput r)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, rowOutputChanged, r)
  void groupsChanged(const Dataset::ColumnGroups& g)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, groupsChanged, g)
  void columnUnitsChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, columnUnitsChanged)
  void timeOutputChanged(Dataset::TimeOutput t)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, timeOutputChanged, t)
  void rowIndexOutputChanged(bool r)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, rowIndexOutputChanged, r)
  void rangeChanged(Dataset::RowRange r)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, rangeChanged, r)
  void maxEventsPerTickChanged(int m)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, maxEventsPerTickChanged, m)
  void gpuOutputsChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, gpuOutputsChanged)
  void viewModeChanged(Dataset::ViewMode m)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, viewModeChanged, m)
  void stripDeltaChanged(bool d)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, stripDeltaChanged, d)
  void editorReadingChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, editorReadingChanged)
  void tableChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, tableChanged)
  void statusChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, statusChanged)
  void playheadChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, playheadChanged)
  void streamMissesChanged()
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, streamMissesChanged)

  PROPERTY(QString, source READ source WRITE setSource NOTIFY sourceChanged)
  PROPERTY(Dataset::Recipe, recipe READ recipe WRITE setRecipe NOTIFY recipeChanged)
  PROPERTY(
      Dataset::StorageMode, storage READ storage WRITE setStorage NOTIFY storageChanged)
  PROPERTY(Dataset::Timing, timing READ timing WRITE setTiming NOTIFY timingChanged)
  PROPERTY(
      Dataset::TimeScale,
      timeScale READ timeScale WRITE setTimeScale NOTIFY timeScaleChanged)
  PROPERTY(
      Dataset::Interpolation,
      interpolation READ interpolation WRITE setInterpolation NOTIFY interpolationChanged)
  PROPERTY(
      Dataset::MissingPolicy, missing READ missing WRITE setMissing NOTIFY missingChanged)
  PROPERTY(
      Dataset::ColumnSelection,
      selection READ selection WRITE setSelection NOTIFY selectionChanged)
  PROPERTY(
      Dataset::RowOutput,
      rowOutput READ rowOutput WRITE setRowOutput NOTIFY rowOutputChanged)
  PROPERTY(
      Dataset::ColumnGroups, groups READ groups WRITE setGroups NOTIFY groupsChanged)
  PROPERTY(
      Dataset::TimeOutput,
      timeOutput READ timeOutput WRITE setTimeOutput NOTIFY timeOutputChanged)
  PROPERTY(
      bool,
      rowIndexOutput READ rowIndexOutput WRITE setRowIndexOutput NOTIFY
          rowIndexOutputChanged)
  PROPERTY(Dataset::RowRange, range READ range WRITE setRange NOTIFY rangeChanged)
  PROPERTY(
      int,
      maxEventsPerTick READ maxEventsPerTick WRITE setMaxEventsPerTick NOTIFY
          maxEventsPerTickChanged)
  PROPERTY(
      Dataset::GpuOutputs,
      gpuOutputs READ gpuOutputs WRITE setGpuOutputs NOTIFY gpuOutputsChanged)
  PROPERTY(
      Dataset::ViewMode, viewMode READ viewMode WRITE setViewMode NOTIFY viewModeChanged)
  PROPERTY(bool, stripDelta READ stripDelta WRITE setStripDelta NOTIFY stripDeltaChanged)

private:
  void init();
  //! The Max gap control, also in a document saved before it existed
  void addMaxGap();
  //! @p structure false: the outlets stay as they are, only their texts
  //! and units follow the table
  void installTable(TablePtr t, bool structure = true);
  void installStream(StreamPtr s, std::shared_ptr<StreamWindow> window, bool structure);
  //! setTable(), the columns expected left as they are: the same columns,
  //! other cells
  void replaceTable(TablePtr t);
  //! What a read gives, at its end: installed when its columns are those
  //! expected, else as expectedColumns() says
  void installRead(TablePtr t, StreamPtr s, std::shared_ptr<StreamWindow> window);
  //! The expected columns become @p c; the table there, or the last read,
  //! made of them
  void expectColumns(const ColumnList& c, bool known);
  //! The table or stream of the last read made of the expected columns
  void conformRead();
  //! The columns the outlets are made of now: the table's, else the
  //! expected ones; null when neither is known
  const ColumnList* currentColumns() const noexcept;
  //! The table with the units of columnUnits(): a copy of its columns'
  //! descriptions when one differs, its cells shared.
  TablePtr withColumnUnits(TablePtr t);
  struct WantedOutlet
  {
    int id;
    QString name;
    QString description;
    Process::PortType type{Process::PortType::Message};
  };
  //! The outlets of @p cols, @p selected of them chosen (@p all: all of
  //! them), with @p groups and the settings there. @p ranges: their
  //! descriptions say the range of their values.
  std::vector<WantedOutlet> wantedOutlets(
      const ColumnList& cols, const std::vector<int>& selected, bool all,
      const ColumnGroups& groups, bool ranges) const;
  std::vector<ColumnOutput> columnOutputsOf(
      const ColumnList& cols, const std::vector<int>& selected, bool all,
      const ColumnGroups& groups) const;
  //! For each wanted outlet, the outlet there it takes: of its name and
  //! kind, else of its id; null for a new one.
  std::vector<Process::Outlet*> matchOutlets(const std::vector<WantedOutlet>& wanted) const;
  //! The unit outlet @p id declares, of columns @p cols
  ossia::unit_t
  outletUnit(int id, const ColumnList& cols, const ColumnGroups& groups) const;
  //! @p structure false: no outlet is added, removed or moved
  void rebuildOutlets(bool structure = true);
  //! What the outlet of @p g says: its kind and layout
  QString gpuOutletDescription(const GpuOutput& g) const;
  //! Each outlet declares the unit of what it emits: not saved with the
  //! ports, declared again once the table is there. True when one changed.
  bool applyUnits();
  void setStatus(Status s, QString error = {});
  //! outletsChanged(), now or at the end of the OutletChanges in progress
  void notifyOutlets();
  //! An outlet of @p type, a GPU one with the gfx plug-in
  Process::Outlet* makeOutlet(Process::PortType type, const QString& name, int id);
  void removeCablesOfPorts(const std::vector<Process::Outlet*>& ports);
  //! The indices of `s` in the table; updates those of its columns found.
  std::vector<int> resolve(ColumnSelection& s) const;
  static std::vector<int> resolveIn(ColumnSelection& s, const ColumnList* cols);
  //! The selection resolved again against the columns there
  void resolveSelection();

  QString m_source;
  Recipe m_recipe;
  StorageMode m_storage{StorageMode::Reference};
  Timing m_timing{Timing::FollowsParent};
  TimeScale m_timeScale;
  Interpolation m_interpolation{Interpolation::Step};
  MissingPolicy m_missing{MissingPolicy::Hold};
  ColumnSelection m_selection;
  std::vector<int> m_selectedColumns;
  RowOutput m_rowOutput{RowOutput::None};
  ColumnGroups m_groups;
  ColumnUnits m_columnUnits;
  //! The units of the columns as read, by name, for those given another
  ossia::flat_map<std::string, std::string> m_readUnits;
  TimeOutput m_timeOutput{TimeOutput::None};
  bool m_rowIndexOutput{};
  RowRange m_range;
  int m_maxEventsPerTick{0};
  ViewMode m_viewMode{ViewMode::Curves};
  bool m_stripDelta{};
  Reading m_editorReading{};
  GpuOutputs m_gpuOutputs;

  ColumnList m_expected;
  bool m_columnsKnown{};
  ColumnChange m_columnChange;
  //! The last read, as read, when its columns are not those expected: the
  //! table installed is made of it; a stream is not played
  TablePtr m_readTable;
  StreamPtr m_readStream;
  std::shared_ptr<StreamWindow> m_readWindow;

  TablePtr m_table;
  StreamPtr m_stream;
  //! Execution state, not the document's: what takeWindow() gives
  mutable std::shared_ptr<StreamWindow> m_window;
  void requestFirstRow() const;
  int64_t m_streamMisses{};
  Status m_status{Status::Empty};
  QString m_loadError;
  int64_t m_wholeFileSize{};
  bool m_loadWhole{};

  int64_t m_playheadRow{-1};
  double m_playheadTime{-1.};
  int64_t m_playedFirst{-1};
  int64_t m_playedLast{-1};
  int64_t m_lastPlayedRow{-1};

  //! The read in flight; a newer one makes its result stale.
  uint64_t m_loadToken{};
  std::shared_ptr<Progress> m_progress;

  //! setCells() of the table being read, in order
  std::vector<CellRange> m_cellsToSet;
  int m_outletChanges{};
  bool m_outletsChanged{};
  //! Outlets removed within OutletChanges, deleted after it notified them
  std::vector<Process::Outlet*> m_retiredOutlets;
  WorkerReplies m_replies{this};
};
}

Q_DECLARE_METATYPE(Dataset::Recipe)
W_REGISTER_ARGTYPE(Dataset::Recipe)
Q_DECLARE_METATYPE(Dataset::StorageMode)
W_REGISTER_ARGTYPE(Dataset::StorageMode)
Q_DECLARE_METATYPE(Dataset::Timing)
W_REGISTER_ARGTYPE(Dataset::Timing)
Q_DECLARE_METATYPE(Dataset::TimeScale)
W_REGISTER_ARGTYPE(Dataset::TimeScale)
Q_DECLARE_METATYPE(Dataset::Interpolation)
W_REGISTER_ARGTYPE(Dataset::Interpolation)
Q_DECLARE_METATYPE(Dataset::MissingPolicy)
W_REGISTER_ARGTYPE(Dataset::MissingPolicy)
Q_DECLARE_METATYPE(Dataset::RowOutput)
W_REGISTER_ARGTYPE(Dataset::RowOutput)
Q_DECLARE_METATYPE(Dataset::ColumnGroups)
W_REGISTER_ARGTYPE(Dataset::ColumnGroups)
Q_DECLARE_METATYPE(Dataset::TimeOutput)
W_REGISTER_ARGTYPE(Dataset::TimeOutput)
Q_DECLARE_METATYPE(Dataset::ViewMode)
W_REGISTER_ARGTYPE(Dataset::ViewMode)
Q_DECLARE_METATYPE(Dataset::RowRange)
W_REGISTER_ARGTYPE(Dataset::RowRange)
Q_DECLARE_METATYPE(Dataset::ColumnSelection)
W_REGISTER_ARGTYPE(Dataset::ColumnSelection)
Q_DECLARE_METATYPE(Dataset::GpuOutputs)
W_REGISTER_ARGTYPE(Dataset::GpuOutputs)

template <>
struct is_custom_serialized<Dataset::ColumnRef> : std::true_type
{
};

template <>
struct TSerializer<DataStream, Dataset::ColumnRef>
{
  static void readFrom(DataStream::Serializer& s, const Dataset::ColumnRef& r)
  {
    s.stream() << QString::fromStdString(r.name);
    s.stream().stream << qint32(r.index);
  }

  static void writeTo(DataStream::Deserializer& s, Dataset::ColumnRef& r)
  {
    QString name;
    qint32 index{};
    s.stream() >> name;
    s.stream().stream >> index;
    r.name = name.toStdString();
    r.index = std::max(-1, int(index));
  }
};
//! What the outlets are made of: the name, unit and kind of a column
template <>
struct is_custom_serialized<Dataset::ColumnInfo> : std::true_type
{
};

template <>
struct TSerializer<DataStream, Dataset::ColumnInfo>
{
  static void readFrom(DataStream::Serializer& s, const Dataset::ColumnInfo& c)
  {
    s.stream() << QString::fromStdString(c.name) << QString::fromStdString(c.unit);
    s.stream().stream << qint8(c.storage) << qint8(c.type) << quint32(c.width);
  }

  static void writeTo(DataStream::Deserializer& s, Dataset::ColumnInfo& c)
  {
    QString name, unit;
    qint8 storage{}, type{};
    quint32 width{};
    s.stream() >> name >> unit;
    s.stream().stream >> storage >> type >> width;
    c = {};
    c.name = name.toStdString();
    c.unit = unit.toStdString();
    c.storage = storage >= 0 && storage <= qint8(Dataset::Storage::Generic)
                    ? Dataset::Storage(storage)
                    : Dataset::Storage::Numeric;
    c.type = ossia::val_type(type);
    c.width = width;
  }
};

template <>
struct is_custom_serialized<Dataset::ColumnGroup> : std::true_type
{
};

template <>
struct TSerializer<DataStream, Dataset::ColumnGroup>
{
  static void readFrom(DataStream::Serializer& s, const Dataset::ColumnGroup& g)
  {
    s.stream() << QString::fromStdString(g.name);
    s.stream().stream << qint32(g.members.size());
    for(const auto& m : g.members)
      s.stream() << QString::fromStdString(m);
    s.stream() << QString::fromStdString(g.unit);
  }

  static void writeTo(DataStream::Deserializer& s, Dataset::ColumnGroup& g)
  {
    QString name, unit;
    qint32 count{};
    s.stream() >> name;
    s.stream().stream >> count;
    g.members.clear();
    if(count > 0 && count <= Dataset::maxGroupMembers)
    {
      g.members.reserve(count);
      for(qint32 i = 0; i < count; i++)
      {
        QString m;
        s.stream() >> m;
        g.members.push_back(m.toStdString());
      }
    }
    s.stream() >> unit;
    g.name = name.toStdString();
    g.unit = unit.toStdString();
  }
};
template <>
struct is_custom_serialized<Dataset::GpuOutput> : std::true_type
{
};

template <>
struct SCORE_PLUGIN_DATASET_EXPORT TSerializer<DataStream, Dataset::GpuOutput>
{
  static void readFrom(DataStream::Serializer& s, const Dataset::GpuOutput& o);
  static void writeTo(DataStream::Deserializer& s, Dataset::GpuOutput& o);
};
W_REGISTER_ARGTYPE(std::vector<int>)
