#pragma once
#include <score/serialization/VisitorInterface.hpp>

#include <score_lib_process_export.h>

#include <verdigris>

namespace ossia::sync
{
struct follow_options;
}

namespace Process
{
/**
 * How a process that publishes a clock drives the interval it is in: whether
 * it does, and the Timecode Synchronizer's options for it.
 */
struct SCORE_LIB_PROCESS_EXPORT FollowSettings
{
  enum Mode : int8_t
  {
    PositionAndSpeed,
    SpeedOnly,
    PositionOnly
  };
  enum NoSync : int8_t
  {
    Stall,
    Zero,
    KeepSpeed
  };

  bool drive{true};
  double offset{};
  Mode mode{PositionAndSpeed};
  NoSync ifNoSync{Stall};
  double jumpThreshold{1.0};
  double maxCorrection{0.1};
  double timeConstant{1.0};
  double smoothing{0.95};
  double deadReckoning{2.0};
  double estimationWindow{0.1};
  double filterStrength{0.8};
  bool jamSync{false};

  bool operator==(const FollowSettings&) const noexcept = default;

  ossia::sync::follow_options toOssia() const noexcept;
};
}

W_REGISTER_ARGTYPE(Process::FollowSettings)
