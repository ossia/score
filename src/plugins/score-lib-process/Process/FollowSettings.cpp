#include "FollowSettings.hpp"

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/sync/follower.hpp>

namespace Process
{
ossia::sync::follow_options FollowSettings::toOssia() const noexcept
{
  using ts = ossia::sync::timecode_synchronizer;
  ossia::sync::follow_options o;
  o.offset = offset;
  o.sync.mode = ts::sync_mode(int(mode));
  o.sync.if_no_sync = ts::no_sync(int(ifNoSync));
  o.sync.jump_threshold = jumpThreshold;
  o.sync.max_speed_correction = maxCorrection;
  o.sync.correction_time_constant = timeConstant;
  o.sync.smoothing = smoothing;
  o.sync.dead_reckoning_timeout = deadReckoning;
  o.sync.estimation_window = estimationWindow;
  o.sync.filter_strength = filterStrength;
  o.sync.jam_sync = jamSync;
  return o;
}
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::FollowSettings& s)
{
  m_stream << s.drive << s.offset << int8_t(s.mode) << int8_t(s.ifNoSync) << s.jumpThreshold
           << s.maxCorrection << s.timeConstant << s.smoothing << s.deadReckoning
           << s.estimationWindow << s.filterStrength << s.jamSync;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::FollowSettings& s)
{
  int8_t mode{}, nosync{};
  m_stream >> s.drive >> s.offset >> mode >> nosync >> s.jumpThreshold >> s.maxCorrection
      >> s.timeConstant >> s.smoothing >> s.deadReckoning >> s.estimationWindow
      >> s.filterStrength >> s.jamSync;
  s.mode = Process::FollowSettings::Mode(mode);
  s.ifNoSync = Process::FollowSettings::NoSync(nosync);
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::FollowSettings& s)
{
  stream.StartObject();
  obj["Drive"] = s.drive;
  obj["Offset"] = s.offset;
  obj["Mode"] = int(s.mode);
  obj["IfNoSync"] = int(s.ifNoSync);
  obj["JumpThreshold"] = s.jumpThreshold;
  obj["MaxCorrection"] = s.maxCorrection;
  obj["TimeConstant"] = s.timeConstant;
  obj["Smoothing"] = s.smoothing;
  obj["DeadReckoning"] = s.deadReckoning;
  obj["EstimationWindow"] = s.estimationWindow;
  obj["FilterStrength"] = s.filterStrength;
  obj["JamSync"] = s.jamSync;
  stream.EndObject();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::FollowSettings& s)
{
  const Process::FollowSettings d;
  assign_with_default(s.drive, obj.tryGet("Drive"), d.drive);
  assign_with_default(s.offset, obj.tryGet("Offset"), d.offset);
  int mode = int(d.mode), nosync = int(d.ifNoSync);
  assign_with_default(mode, obj.tryGet("Mode"), int(d.mode));
  assign_with_default(nosync, obj.tryGet("IfNoSync"), int(d.ifNoSync));
  s.mode = Process::FollowSettings::Mode(mode);
  s.ifNoSync = Process::FollowSettings::NoSync(nosync);
  assign_with_default(s.jumpThreshold, obj.tryGet("JumpThreshold"), d.jumpThreshold);
  assign_with_default(s.maxCorrection, obj.tryGet("MaxCorrection"), d.maxCorrection);
  assign_with_default(s.timeConstant, obj.tryGet("TimeConstant"), d.timeConstant);
  assign_with_default(s.smoothing, obj.tryGet("Smoothing"), d.smoothing);
  assign_with_default(s.deadReckoning, obj.tryGet("DeadReckoning"), d.deadReckoning);
  assign_with_default(
      s.estimationWindow, obj.tryGet("EstimationWindow"), d.estimationWindow);
  assign_with_default(s.filterStrength, obj.tryGet("FilterStrength"), d.filterStrength);
  assign_with_default(s.jamSync, obj.tryGet("JamSync"), d.jamSync);
}
