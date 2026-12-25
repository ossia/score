#pragma once
#include <ossia/detail/small_vector.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/triple_buffer.hpp>

#include <Dataset/Playback.hpp>
#include <Dataset/PlaybackTypes.hpp>
#include <Dataset/Rows.hpp>
#include <Dataset/Table.hpp>

#include <score_plugin_dataset_export.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace Dataset
{
class StreamWindow;
struct Recipe;

//! How TimeOutput::Raw sends the times @p times of a table read with @p r:
//! the nanoseconds of a unit of the file, and whether every time is a whole
//! number of them that fits an int.
struct RawTime
{
  double nsPerUnit{1e9};
  bool isInt{};
};
SCORE_PLUGIN_DATASET_EXPORT
RawTime rawTimeFormat(const Recipe& r, std::span<const int64_t> times) noexcept;
struct GpuFeed;
//! What the node can change without being rebuilt.
struct NodeParams
{
  Interpolation interpolation{Interpolation::Step};
  MissingPolicy missing{MissingPolicy::Hold};
  RowOutput rowOutput{RowOutput::None};
  int maxEventsPerTick{};
  TimeOutput timeOutput{TimeOutput::Milliseconds};
  //! The Time outlet counts from the first row: the times are dates
  bool timeFromFirstRow{};
  //! TimeOutput::Raw: nanoseconds per unit of the file's times, and whether
  //! they are sent as ints (rawTimeFormat)
  double rawNsPerUnit{1e9};
  bool rawInt{};
  //! Interpolate crosses at most this many missing rows in a row
  int64_t maxGap{Playback::maxMissingScan};
  bool operator==(const NodeParams&) const noexcept = default;
};

//! One outlet of the node, in the order of the process's outlets.
struct NodeOutput
{
  enum Kind : uint8_t
  {
    Column,
    Row,
    Flags,
    //! The time of the row, in NodeParams::timeOutput
    Time,
    //! The index of the row in the table
    RowIndex,
    //! Columns of one number each, as one vecN; more than 4 as a list
    Group
  } kind{Column};
  //! Column: index in the table.
  int column{-1};
  //! Group: the columns, in the order of the vector
  ossia::small_vector<int, 4> members;
};

/**
 * @brief Plays the rows of a table, each at its sample in the tick.
 *
 * Built on the UI thread with everything it needs: running it allocates only
 * for list and generic values (the Row and Flags outlets included). The
 * outlets hold a value per frame of the largest buffer: the values written in
 * a buffer are on distinct frames.
 *
 * Rows due in one frame, or in one bucket of maxEventsPerTick, play as the
 * last of them: the work of a tick depends on its frames, not on its rows.
 *
 * A streamed table plays from the chunks of its window: a row that is not
 * loaded when it plays is skipped (the outlets keep their last value),
 * counted as a miss, and its chunk asked for at once.
 */
class SCORE_PLUGIN_DATASET_EXPORT dataset_node final : public ossia::nonowning_graph_node
{
public:
  dataset_node(
      TablePtr table, std::span<const NodeOutput> outputs, Timing timing, RowRange range,
      NodeParams params, float speed, bool loop, int bufferSize,
      std::shared_ptr<StreamWindow> window = {}, Calendar calendar = Calendar::None);
  ~dataset_node() override;

  std::string label() const noexcept override;
  //! A new buffer: its controls are not applied yet.
  void begin_execution() noexcept override;
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override;

  //! The parameters of the process; the gap stays the one its control gave
  void set_params(const NodeParams& p) noexcept
  {
    const int64_t gap = m_params.maxGap;
    m_params = p;
    m_params.maxGap = gap;
  }
  void set_max_gap(int64_t g) noexcept
  {
    m_params.maxGap = std::clamp<int64_t>(g, 0, Playback::maxMissingScan);
  }
  void set_speed(float s) noexcept;
  //! Score time per data time (TimeScale::ratio()): under Timing::Internal
  //! a row plays at its time times this, divided by the speed.
  void set_time_scale(double ratio) noexcept;
  void set_loop(bool l) noexcept { m_loop = l; }
  //! Jumps to a point in [0, 1] of the data on the next tick.
  void scrub(double position) noexcept;
  //! The GPU outlets follow the row playing: given before the node runs.
  void set_gpu_feed(std::shared_ptr<GpuFeed> f) noexcept { m_gpu = std::move(f); }

  const Playback::Span& span() const noexcept { return m_span; }
  //! The time scale set; on the thread that runs the node
  double timeScale() const noexcept { return m_timeScale; }
  //! Set at construction: read from any thread
  Calendar calendar() const noexcept { return m_calendar; }
  const TablePtr& table() const noexcept { return m_table; }
  const std::shared_ptr<StreamWindow>& window() const noexcept { return m_window; }
  //! Rows a streamed table did not have loaded when they played.
  int64_t misses() const noexcept { return m_misses; }
  //! How many times the rows were looked up instead of followed.
  int64_t searches() const noexcept { return m_searches; }
  //! How many times the date a row is due was computed.
  int64_t lookups() const noexcept { return m_lookups; }
  //! How many cells were looked at back from a missing one.
  int64_t scanned() const noexcept;
  //! The repetition of the loop that played last, from 0; 0 when not
  //! looping. On the thread that runs the node.
  int64_t repetition() const noexcept { return m_repetition; }

  ossia::value_inlet speed_in;
  ossia::value_inlet loop_in;
  ossia::value_inlet position_in;
  ossia::value_inlet max_gap_in;

  //! What the UI shows of the playback, published once per tick.
  struct Shown
  {
    //! The row playing and its data time; -1 when none.
    int64_t row{-1};
    int64_t time{-1};
    //! The rows of the last tick that played some, [first, last]; -1: none
    //! yet. Kept over the ticks without a row: sparse rows stay visible.
    int64_t groupFirst{-1};
    int64_t groupLast{-1};
  };
  //! Produced by the thread that runs the node, consumed by the UI.
  ossia::triple_buffer<Shown> shown{Shown{}};

private:
  struct Pending
  {
    int64_t row{-1};
    int64_t frame{};
    int64_t bucket{};
  };
  struct Out
  {
    std::unique_ptr<ossia::value_outlet> port;
    NodeOutput::Kind kind{};
    int column{-1};
    //! Numeric columns: floats per row; 0 for the others
    uint32_t width{};
    //! Group: its columns; empty when they are not all there
    ossia::small_vector<int, 4> members;
    Pending pending;
    //! Where the last look back for a valid cell of each column started:
    //! played in order, a missing cell is looked for from there, not
    //! maxMissingScan rows back on each tick. One per member of a group.
    ossia::small_vector<Playback::Lookback, 4> lookback;
  };
  //! The look back of an outlet's column @p k, none for a streamed table:
  //! its rows come and go with the chunks
  Playback::Lookback* lookback(Out& o, int k = 0) noexcept
  {
    return m_window || k >= std::ssize(o.lookback) ? nullptr : &o.lookback[k];
  }

  //! The controls received for the samples [from, to] of the request; those
  //! received before its first sample count as on it.
  void applyControls(int64_t from, int64_t to) noexcept;
  //! The first sample after `after` a control is received for; the end of
  //! the request if none.
  int64_t nextControl(int64_t after) const noexcept;
  //! The part [prev, date) of the request, on the frames [frameLo, frameHi].
  void runSegment(
      const ossia::token_request& t, double ratio, int64_t prev, int64_t date,
      int64_t frameLo, int64_t frameHi, bool transportJump, bool last) noexcept;
  //! Internal: the data at `date` shifted into the loop, counting the
  //! repetitions it skips. False when the cursor no longer follows.
  bool wrapLoops(int64_t date) noexcept;
  //! Internal, looping, the cursor on the first row: the repetitions that
  //! start and end in the bucket where this one starts are skipped.
  void skipLoops(const ossia::token_request& t, double ratio, int64_t date) noexcept;
  //! Internal: the rows due in [from, to) of the timeline.
  int64_t playDue(
      const ossia::token_request& t, double ratio, int64_t from, int64_t to,
      bool search) noexcept;
  //! FollowsParent: the rows due in [prev, date), and on `date` if inclusive.
  int64_t playSegment(
      const ossia::token_request& t, double ratio, double from, int64_t prev,
      int64_t date, bool inclusive, double flicksPerNs, bool search) noexcept;
  //! From row `r`, the rows `due` before `to` (or on it, inclusive), a
  //! bucket at a time.
  template <typename Due>
  int64_t playRows(
      const ossia::token_request& t, double ratio, int64_t r, int64_t to,
      bool inclusive, Due due) noexcept;
  //! The rows [first, last], all in `bucket`: the last one of each outlet.
  template <typename FrameOf>
  void playBucket(int64_t first, int64_t last, int64_t bucket, FrameOf frameOf) noexcept;
  int64_t frameAt(const ossia::token_request& t, double ratio, int64_t flicks)
      const noexcept;
  int64_t bucketOf(int64_t frame) const noexcept;
  bool anyMissing(int64_t row) const noexcept;
  void pend(Out& o, int64_t row, int64_t frame, int64_t bucket) noexcept;
  void flush(Out& o) noexcept;
  void flushAll() noexcept;
  //! The values at data time `ns`, written at `frame`; `interpolatedOnly`:
  //! only the numeric columns between two rows, for a tick without a row.
  void emitAt(double ns, int64_t frame, bool interpolatedOnly) noexcept;
  void writeColumn(Out& o, int64_t row, int64_t frame) noexcept;
  //! The floats @p v of a cell; @p row: the row they are the cell of, sent
  //! exactly when the column has exact values; -1: between rows
  void writeNumeric(Out& o, std::span<const float> v, int64_t frame, int64_t row) noexcept;
  void writeGroup(Out& o, int64_t row, int64_t frame) noexcept;
  void writeVector(Out& o, int64_t frame) noexcept;
  ossia::value rowValue(int64_t row) const;
  ossia::value flagsValue(int64_t row) const;
  //! A float or an int: no allocation
  ossia::value timeValue(int64_t row) const noexcept;

  //! Streamed and not loaded: counted, and asked for.
  bool unavailable(int64_t row) noexcept;
  //! The row at data time `ns` is loaded.
  bool lateRowRead(double ns) const noexcept;

  TablePtr m_table;
  std::shared_ptr<StreamWindow> m_window;
  std::shared_ptr<GpuFeed> m_gpu;
  Rows m_rows;
  Playback::Span m_span;
  std::vector<Out> m_outs;
  std::vector<float> m_scratch;
  //! The columns of the cells of a row or flags value, in their order, and
  //! their names: made with the node, copied on the audio thread
  std::vector<int> m_cellColumns;
  std::vector<std::string> m_cellNames;
  std::vector<ossia::value> m_flagNames;

  Timing m_timing{};
  NodeParams m_params;
  //! The Speed control
  float m_speedControl{1.f};
  double m_timeScale{1.};
  //! The rows' dates played on the calendar (TimeScale::calendar)
  Calendar m_calendar{Calendar::None};
  //! Data time per score time: the speed over the time scale
  double m_speed{1.};
  bool m_loop{};

  // Playback state
  ossia::time_value m_lastDate{};
  Playback::InternalClock m_clock; // Internal: data time of a date
  int64_t m_repetition{};
  int64_t m_loops{};               // Internal, looping: repetitions before
  double m_offset{}; // FollowsParent: scrubbed away from the timeline
  double m_lastTo{-1.};
  int64_t m_cursor{};
  int64_t m_searches{};
  int64_t m_lookups{};
  int64_t m_misses{};
  double m_scrubTarget{};
  int64_t m_groupFirst{-1};
  int64_t m_groupLast{-1};
  //! Rows played in the tick being run
  int64_t m_tickFirst{-1};
  int64_t m_tickLast{-1};
  int64_t m_tickStart{};
  int64_t m_tickLength{};
  //! Frames of the part of the request being played
  int64_t m_frameLo{};
  int64_t m_frameHi{};
  //! Data time where the request ends
  double m_end{};
  //! Data time where the jump of the part lands
  double m_jumpFrom{};
  //! The controls not applied yet: received for [m_controlsFrom,
  //! m_controlsTo) of the buffer
  int64_t m_controlsFrom{std::numeric_limits<int64_t>::min()};
  int64_t m_controlsTo{};
  bool m_started{};
  bool m_cursorValid{};
  bool m_scrubPending{};
  //! Jumped forward: the state where it lands is sent at the start of the
  //! part, unless a row is due in its first bucket
  bool m_jumpPending{};
  //! The row playing was not loaded when its turn came: sent once it is, no
  //! other one having played
  bool m_late{};
};
}
