#pragma once
#include <Process/TimeValue.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/math/safe_math.hpp>

#include <QObject>

#include <score_plugin_scenario_export.h>

#include <chrono>
#include <optional>
#include <verdigris>

class DataStream;
class JSONObject;

namespace Scenario
{
class IntervalModel;

// A container class to separate management of the duration of a interval.
class SCORE_PLUGIN_SCENARIO_EXPORT IntervalDurations final : public QObject
{
  // These dates are relative to the beginning of the interval.

  SCORE_SERIALIZE_FRIENDS

  W_OBJECT(IntervalDurations)
public:
  IntervalDurations(IntervalModel& model)
      : m_model{model}
  {
  }

  ~IntervalDurations();

  IntervalDurations& operator=(const IntervalDurations& other);

  const TimeVal& defaultDuration() const { return m_defaultDuration; }

  TimeVal minDuration() const
  {
    if(m_isMinNull)
      return TimeVal::zero();
    return m_minDuration;
  }

  TimeVal maxDuration() const
  {
    if(m_isMaxInfinite)
      return TimeVal{TimeVal::infinity};
    return m_maxDuration;
  }

  const double& playPercentage() const { return m_playPercentage; }

  double speed() const { return m_speed; }

  bool isRigid() const { return m_rigidity; }

  TimeVal guiDuration() const { return m_guiDuration; }

  bool isMinNull() const { return m_isMinNull; }

  bool isMaxInfinite() const { return m_isMaxInfinite; }

  //! What a resize changes. The minimum and the maximum are there even when
  //! isMinNull() and isMaxInfinite() hide them.
  struct Bounds
  {
    TimeVal defaultDuration{};
    TimeVal min{};
    TimeVal max{};
  };
  Bounds bounds() const noexcept
  {
    return {m_defaultDuration, m_minDuration, m_maxDuration};
  }

  void setDefaultDuration(const TimeVal& arg);
  void setMinDuration(const TimeVal& arg);
  void setMaxDuration(const TimeVal& arg);
  void setGuiDuration(TimeVal guiDuration);
  //! While a view shows the interval at another length than its own, the
  //! one that is saved and copied; none for guiDuration itself.
  void setGuiDurationToSave(std::optional<TimeVal> t) noexcept
  {
    m_guiDurationToSave = t;
  }
  //! It follows the interval when it gets longer, as guiDuration does.
  TimeVal guiDurationToSave() const noexcept
  {
    return m_guiDurationToSave.value_or(m_guiDuration);
  }

  void setPlayPercentage(double arg);
  void setRigid(bool arg);
  void setMinNull(bool isMinNull);
  void setMaxInfinite(bool isMaxInfinite);
  void setSpeed(double Speed)
  {
    if(m_speed == Speed || !ossia::safe_isfinite(Speed))
      return;

    m_speed = Speed;
    speedChanged(Speed);
  }

  void checkConsistency();

  // Modification algorithms that keep everything consistent
  class SCORE_PLUGIN_SCENARIO_EXPORT Algorithms
  {
  public:
    static void setDurationInBounds(IntervalModel& cstr, const TimeVal& time);
    static void fixAllDurations(IntervalModel& cstr, const TimeVal& time);
    static void changeAllDurations(IntervalModel& cstr, const TimeVal& time);
    //! From what the interval was, whatever was made of it since.
    static void
    changeAllDurations(IntervalModel& cstr, const TimeVal& time, const Bounds& from);
    static void scaleAllDurations(IntervalModel& cstr, const TimeVal& time);
  };

public:
  void defaultDurationChanged(const TimeVal& arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, defaultDurationChanged, arg)
  void minDurationChanged(const TimeVal& arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, minDurationChanged, arg)
  void maxDurationChanged(const TimeVal& arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, maxDurationChanged, arg)
  void positionChanged(double arg) // Always fire
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, positionChanged, arg)
  void playPercentageChanged(double arg) // Rate-limited
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, playPercentageChanged, arg)
  void rigidityChanged(bool arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, rigidityChanged, arg)
  void minNullChanged(bool isMinNull)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, minNullChanged, isMinNull)
  void maxInfiniteChanged(bool isMaxInfinite)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, maxInfiniteChanged, isMaxInfinite)
  void speedChanged(double speed)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, speedChanged, speed)
  void guiDurationChanged(TimeVal guiDuration)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, guiDurationChanged, guiDuration)

  PROPERTY(double, speed READ speed WRITE setSpeed NOTIFY speedChanged, W_Final)
  PROPERTY(
      bool,
      isMaxInfinite READ isMaxInfinite WRITE setMaxInfinite NOTIFY maxInfiniteChanged,
      W_Final)
  PROPERTY(
      bool, isMinNull READ isMinNull WRITE setMinNull NOTIFY minNullChanged, W_Final)
  PROPERTY(bool, isRigid READ isRigid WRITE setRigid NOTIFY rigidityChanged, W_Final)
  PROPERTY(
      double,
      percentage READ playPercentage WRITE setPlayPercentage NOTIFY
          playPercentageChanged,
      W_Final)
  PROPERTY(
      double,
      position READ playPercentage WRITE setPlayPercentage NOTIFY
          playPercentageChanged,
      W_Final)
  PROPERTY(
      TimeVal,
      guiDuration READ guiDuration WRITE setGuiDuration NOTIFY guiDurationChanged,
      W_Final)
  PROPERTY(
      TimeVal, max READ maxDuration WRITE setMaxDuration NOTIFY maxDurationChanged,
      W_Final)
  PROPERTY(
      TimeVal, min READ minDuration WRITE setMinDuration NOTIFY minDurationChanged,
      W_Final)
  PROPERTY(
      TimeVal,
      default READ defaultDuration WRITE setDefaultDuration NOTIFY
          defaultDurationChanged,
      W_Final)
private:
  void fitGuiDurationToSave(TimeVal least) noexcept;

  IntervalModel& m_model;

  TimeVal m_defaultDuration{TimeVal::fromMsecs(200)};
  TimeVal m_minDuration{m_defaultDuration};
  TimeVal m_maxDuration{m_defaultDuration};
  TimeVal m_guiDuration{m_defaultDuration};
  std::optional<TimeVal> m_guiDurationToSave;

  double m_playPercentage{}; // Between 0 and 1.
  double m_emittedPlayPercentage{};
  double m_speed{1};
  bool m_rigidity{true};
  bool m_isMinNull{false};
  bool m_isMaxInfinite{false};
};
}
