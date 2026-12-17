#pragma once
#include <Process/Process.hpp>

#include <score/serialization/VisitorCommon.hpp>

#include <Dataset/Metadata.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <verdigris>

#include <memory>

namespace Process
{
class ValueInlet;
struct FloatSlider;
struct Toggle;
}

namespace Dataset
{
//! Whether the .score keeps a reference to the file or the table itself.
enum class StorageMode : int8_t
{
  Reference,
  Embedded
};

//! FollowsParent: the data span is stretched over the process duration.
//! Internal: the rows play at their own times, scaled by Speed.
enum class Timing : int8_t
{
  FollowsParent,
  Internal
};

enum class Interpolation : int8_t
{
  Step,
  Linear,
  Cubic
};

//! What happens with a missing (NaN) cell.
enum class MissingPolicy : int8_t
{
  Hold,
  Interpolate,
  Skip,
  Flag
};

//! An extra outlet with the whole row.
enum class RowOutput : int8_t
{
  None,
  List,
  Map
};

//! The rows played; last = -1: up to the end.
struct RowRange
{
  int64_t first{0};
  int64_t last{-1};
  bool operator==(const RowRange&) const noexcept = default;
};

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
  static constexpr int rowOutletId = 900;
  static constexpr int flagsOutletId = 901;
  static constexpr int columnOutletId(std::size_t column) noexcept
  {
    return 1000 + int(column);
  }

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
    init();
  }

  QString prettyName() const noexcept override;

  const QString& source() const noexcept { return m_source; }
  void setSource(const QString& s);
  const Recipe& recipe() const noexcept { return m_recipe; }
  void setRecipe(const Recipe& r);
  StorageMode storage() const noexcept { return m_storage; }
  void setStorage(StorageMode s);
  Timing timing() const noexcept { return m_timing; }
  void setTiming(Timing t);
  Interpolation interpolation() const noexcept { return m_interpolation; }
  void setInterpolation(Interpolation i);
  MissingPolicy missing() const noexcept { return m_missing; }
  void setMissing(MissingPolicy m);
  //! Indices in the table's columns; empty: all of them.
  const std::vector<int>& selectedColumns() const noexcept { return m_selectedColumns; }
  void setSelectedColumns(const std::vector<int>& c);
  RowOutput rowOutput() const noexcept { return m_rowOutput; }
  void setRowOutput(RowOutput r);
  RowRange range() const noexcept { return m_range; }
  void setRange(RowRange r);
  //! 0: at most one row per sample frame and column.
  int maxEventsPerTick() const noexcept { return m_maxEventsPerTick; }
  void setMaxEventsPerTick(int m);

  //! The columns that have an outlet, in outlet order.
  std::vector<int> outputColumns() const;

  const TablePtr& table() const noexcept { return m_table; }
  //! GUI thread: installs a new table and rebuilds the column outlets.
  //! Outlets of columns still there keep their cables.
  void setTable(TablePtr t);

  Status status() const noexcept { return m_status; }
  const QString& loadError() const noexcept { return m_loadError; }

  //! Reference mode: reads the file again on a worker thread. The table is
  //! installed with setTable() when it arrives.
  void reload();

  Process::FloatSlider& speed() const noexcept;
  Process::Toggle& loop() const noexcept;
  Process::ValueInlet& position() const noexcept;

  void sourceChanged(const QString& s)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, sourceChanged, s)
  void recipeChanged(const Dataset::Recipe& r)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, recipeChanged, r)
  void storageChanged(Dataset::StorageMode s)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, storageChanged, s)
  void timingChanged(Dataset::Timing t)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, timingChanged, t)
  void interpolationChanged(Dataset::Interpolation i)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, interpolationChanged, i)
  void missingChanged(Dataset::MissingPolicy m)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, missingChanged, m)
  void selectedColumnsChanged(const std::vector<int>& c)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, selectedColumnsChanged, c)
  void rowOutputChanged(Dataset::RowOutput r)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, rowOutputChanged, r)
  void rangeChanged(Dataset::RowRange r)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, rangeChanged, r)
  void maxEventsPerTickChanged(int m)
      E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, maxEventsPerTickChanged, m)
  void tableChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, tableChanged)
  void statusChanged() E_SIGNAL(SCORE_PLUGIN_DATASET_EXPORT, statusChanged)

  PROPERTY(QString, source READ source WRITE setSource NOTIFY sourceChanged)
  PROPERTY(Dataset::Recipe, recipe READ recipe WRITE setRecipe NOTIFY recipeChanged)
  PROPERTY(
      Dataset::StorageMode, storage READ storage WRITE setStorage NOTIFY storageChanged)
  PROPERTY(Dataset::Timing, timing READ timing WRITE setTiming NOTIFY timingChanged)
  PROPERTY(
      Dataset::Interpolation,
      interpolation READ interpolation WRITE setInterpolation NOTIFY interpolationChanged)
  PROPERTY(
      Dataset::MissingPolicy, missing READ missing WRITE setMissing NOTIFY missingChanged)
  PROPERTY(
      std::vector<int>,
      selectedColumns READ selectedColumns WRITE setSelectedColumns NOTIFY
          selectedColumnsChanged)
  PROPERTY(
      Dataset::RowOutput,
      rowOutput READ rowOutput WRITE setRowOutput NOTIFY rowOutputChanged)
  PROPERTY(Dataset::RowRange, range READ range WRITE setRange NOTIFY rangeChanged)
  PROPERTY(
      int,
      maxEventsPerTick READ maxEventsPerTick WRITE setMaxEventsPerTick NOTIFY
          maxEventsPerTickChanged)

private:
  void init();
  void rebuildOutlets();
  void setStatus(Status s, QString error = {});
  void removeCablesOfPorts(const std::vector<Process::Outlet*>& ports);

  QString m_source;
  Recipe m_recipe;
  StorageMode m_storage{StorageMode::Reference};
  Timing m_timing{Timing::FollowsParent};
  Interpolation m_interpolation{Interpolation::Step};
  MissingPolicy m_missing{MissingPolicy::Hold};
  std::vector<int> m_selectedColumns;
  RowOutput m_rowOutput{RowOutput::None};
  RowRange m_range;
  int m_maxEventsPerTick{0};

  TablePtr m_table;
  Status m_status{Status::Empty};
  QString m_loadError;

  //! The read in flight; a newer one makes its result stale.
  uint64_t m_loadToken{};
  std::shared_ptr<Progress> m_progress;
};
}

Q_DECLARE_METATYPE(Dataset::Recipe)
W_REGISTER_ARGTYPE(Dataset::Recipe)
Q_DECLARE_METATYPE(Dataset::StorageMode)
W_REGISTER_ARGTYPE(Dataset::StorageMode)
Q_DECLARE_METATYPE(Dataset::Timing)
W_REGISTER_ARGTYPE(Dataset::Timing)
Q_DECLARE_METATYPE(Dataset::Interpolation)
W_REGISTER_ARGTYPE(Dataset::Interpolation)
Q_DECLARE_METATYPE(Dataset::MissingPolicy)
W_REGISTER_ARGTYPE(Dataset::MissingPolicy)
Q_DECLARE_METATYPE(Dataset::RowOutput)
W_REGISTER_ARGTYPE(Dataset::RowOutput)
Q_DECLARE_METATYPE(Dataset::RowRange)
W_REGISTER_ARGTYPE(Dataset::RowRange)
W_REGISTER_ARGTYPE(std::vector<int>)
