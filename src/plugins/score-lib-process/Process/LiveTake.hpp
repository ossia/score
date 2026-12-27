#pragma once
#include <QGraphicsObject>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QString>

#include <score/graphics/Envelope.hpp>

#include <score_lib_process_export.h>

#include <verdigris>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

class QFont;
class QPainter;
class QRectF;
namespace Process
{
/**
 * What a recording has recorded so far, for the views of the box it records
 * into to show while it records. It is no part of the document: the take
 * becomes processes when the recording ends, in one undoable step.
 *
 * GUI thread only: the recording updates it and emits changed().
 */
class SCORE_LIB_PROCESS_EXPORT LiveTake final : public QObject
{
  W_OBJECT(LiveTake)
public:
  enum Kind
  {
    Audio,
    Midi,
    Values,
    Video
  };

  LiveTake(QObject* interval, Kind kind, QString name);
  ~LiveTake() override;

  //! The box it records into
  QPointer<QObject> interval;
  Kind kind{};
  QString name;
  //! Where it will be in the node view, if it was asked for
  std::optional<QPointF> nodePosition;
  //! For a take placed in a new box of `scenario`, a process of `interval`:
  //! where that box goes, its height in the scenario between 0 and 1
  std::optional<double> scenarioY;
  QPointer<const QObject> scenario;
  //! It becomes a new process (not merged into one), which the node view shows
  bool newProcess{true};
  //! Merged into this process: shown over it
  QPointer<const QObject> process;
  //! It becomes an interval of this process, a track
  QPointer<const QObject> host;
  //! Merged into a curve: its min and max. The values are drawn at its scale,
  //! over the whole height of its slot, so that they line up with it.
  std::optional<std::pair<double, double>> range;

  //! Recording, or waiting for its start
  bool recording{};
  //! Waiting while the count-in clicks
  bool countingIn{};
  //! Dates in the box, in flicks
  int64_t start{};
  int64_t end{};
  //! A take of a known length, e.g. bars: it is shown that long from the
  //! start, filled as it records
  int64_t length{};
  //! Placed as a loop of `length` from `loopOrigin`, turned so that each
  //! moment of the box plays what was played there: what is recorded is
  //! shown where it will play
  bool turned{};
  int64_t loopOrigin{};
  //! Recorded pass after pass, each this long; 0: in one go
  int64_t passLength{};
  //! Which one records, from 1; 0 without passes
  int64_t pass() const noexcept
  {
    return passLength > 0 ? std::max<int64_t>(0, end - start - 1) / passLength + 1 : 0;
  }

  //! Audio: the loudest sample of each `peakPeriod` flicks from `start`, 0 to 1
  std::vector<float> peaks;
  int64_t peakPeriod{1};

  struct Note
  {
    int64_t start{};
    //! -1 while held
    int64_t end{-1};
    uint8_t pitch{};
    uint8_t velocity{};
  };
  std::vector<Note> notes;

  //! The values of one number of what is recorded (x, y, z... of a vec, or
  //! of a list), in the order they came: drawn in time proportional to the
  //! pixels shown, not to how many there are
  struct Series
  {
    std::vector<int64_t> dates;
    //! Each value from the first, `base`: a float holds the difference from
    //! it where it would not hold the value (1000000001 and 1000000002 are
    //! one float)
    double base{};
    score::MinMaxPyramid relative;

    std::size_t size() const noexcept { return dates.size(); }
    double value(std::size_t i) const noexcept { return base + relative.value(i); }
    //! Over [first, last), which must not be empty
    std::pair<double, double> range(std::size_t first, std::size_t last) const noexcept
    {
      const auto [lo, hi] = relative.range(first, last);
      return {base + lo, base + hi};
    }
  };
  std::vector<Series> values;
  //! The range of every value received
  double lowest{std::numeric_limits<double>::max()};
  double highest{std::numeric_limits<double>::lowest()};
  //! A value of the number `component`, dated in the box, after the others
  void addValue(int64_t date, double value, int component);
  //! The earliest date of the values added since it was last reset, for the
  //! views to redraw only from there when changed() comes
  int64_t changedFrom{std::numeric_limits<int64_t>::max()};
  std::size_t valueCount() const noexcept;

  int64_t frames{};

  void changed() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, changed)

  //! Draws what was recorded between box dates `from` and `to` in `rect`
  void paintContent(QPainter& p, const QRectF& rect, int64_t from, int64_t to) const;
  //! "Recording 0:03", "Recording 0:03 x2" in the second pass, "Counting in" or
  //! "Waiting"
  QString status() const;
  //! The same without the word, once it records: "0:03 x2"
  QString elapsed() const;
};

}
namespace Process
{
class Port;
}
W_REGISTER_ARGTYPE(Process::LiveTake*)
W_REGISTER_ARGTYPE(const Process::Port*)
namespace Process
{
//! Of what records, or is about to
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT QColor recordRed() noexcept;

//! What is written over a take while it records, in this width: its name shortens
//! first, then only the time is left.
struct SCORE_LIB_PROCESS_EXPORT LiveTakeTitle
{
  LiveTakeTitle(const LiveTake& take, const QFont& font, double width);

  QString name;
  QString status;
  double statusWidth{};
  //! Room for the sign of what records
  bool sign{};
};

/**
 * The takes being recorded, of every document; views of a box show those
 * recorded into it.
 */
class SCORE_LIB_PROCESS_EXPORT LiveTakes final : public QObject
{
  W_OBJECT(LiveTakes)
public:
  static LiveTakes& instance();

  void add(LiveTake* t);
  void remove(LiveTake* t);
  const std::vector<LiveTake*>& takes() const noexcept { return m_takes; }

  void added(LiveTake* t) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, added, t)
  void removed(LiveTake* t) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, removed, t)

private:
  std::vector<LiveTake*> m_takes;
};

class ProcessModel;
class Port;
/**
 * The ports armed for recording: what they carry is kept while playback runs,
 * for the Record button and for Capture. An outlet records what its process
 * plays, an inlet what reaches it. UI state of the session: not in the
 * document, not undoable.
 *
 * And the processes that asked for the takes, such as tracks: that is in the
 * document, they say it here.
 */
class SCORE_LIB_PROCESS_EXPORT RecordArm final : public QObject
{
  W_OBJECT(RecordArm)
public:
  static RecordArm& instance();

  //! Set by the recording plug-in: the views show the arm toggles
  bool enabled{};

  bool armed(const Port& p) const noexcept;
  void setArmed(const Port& p, bool b);
  //! One of its ports is armed
  bool armed(const ProcessModel& p) const noexcept;
  //! The toggle of a process: arms its main output, the first sound or MIDI
  //! one; disarms every port of it
  void setArmed(const ProcessModel& p, bool b);
  //! The armed ports of a document (those that still exist)
  std::vector<const Port*> armedIn(const QObject& document) const;
  //! The ports a toggle is shown for: those that carry sound or MIDI
  static bool canArm(const Port& p) noexcept;
  //! The processes a toggle is shown for: those with such an output
  static bool canArm(const ProcessModel& p) noexcept;
  //! The output the toggle of a process arms
  static const Port* mainOutput(const ProcessModel& p) noexcept;

  //! Whether the takes recorded next to `p` go in it
  void setHost(const ProcessModel& p, bool b);
  //! In the order in which they were armed
  std::vector<const ProcessModel*> hostsIn(const QObject& document) const;
  void hostsChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, hostsChanged)

  //! `p` is null for a port deleted while armed
  void armedChanged(const Port* p, bool b)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, armedChanged, p, b)

private:
  std::vector<QPointer<const Port>> m_armed;
  std::vector<QPointer<const ProcessModel>> m_hosts;
};

/**
 * A take being recorded, as a node of the node view of its box: where it will
 * be placed, with what it recorded so far.
 */
class SCORE_LIB_PROCESS_EXPORT LiveTakeNode final : public QGraphicsObject
{
public:
  static constexpr double width = 300.;
  static constexpr double height = 120.;
  LiveTakeNode(LiveTake& take, QGraphicsItem* parent);
  QRectF boundingRect() const override;
  void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override;
  LiveTake* take() const noexcept { return m_take; }

private:
  QPointer<LiveTake> m_take;
};

/**
 * A take being recorded, over the dates of its box it covers, in the
 * timeline.
 */
class SCORE_LIB_PROCESS_EXPORT LiveTakeSpan final : public QGraphicsObject
{
public:
  LiveTakeSpan(LiveTake& take, QGraphicsItem* parent);
  //! Flicks per pixel, and the height of the box's rack
  void setGeometry(double zoom, double top, double height);
  //! Drawn over the process it records into, which shows through
  void setOverlay(bool b);
  QRectF boundingRect() const override;
  //! Where the take is drawn, in the item: its dates at the box's scale
  QRectF drawnRect() const noexcept { return m_rect; }
  void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override;
  LiveTake* take() const noexcept { return m_take; }

private:
  void layout();
  QPointer<LiveTake> m_take;
  bool m_overlay{};
  //! What was drawn last: a take that only grew is redrawn from where it
  //! changed, not all over
  QString m_status;
  double m_lowest{}, m_highest{};
  std::optional<std::pair<double, double>> m_range;
  double m_drawnZoom{};
  bool m_recording{};
  double m_zoom{1.};
  double m_top{};
  double m_height{40.};
  //! Where the take is drawn
  QRectF m_rect;
  //! m_rect, wider by steps: the cached drawing keeps its size while the take
  //! grows, and only what was added is drawn again
  QRectF m_bounds;
};
}
