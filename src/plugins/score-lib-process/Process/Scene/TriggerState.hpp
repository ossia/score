#pragma once
#include <ossia/detail/flat_map.hpp>

#include <cstdint>

namespace Process
{
//! What the execution does with the trigger of a scene or of a clip. Never
//! saved.
enum class TriggerState : uint8_t
{
  Idle,
  Armed,
  //! For a moment
  Fired,
  //! One of its addresses does not exist
  Broken
};
//! By the id of the scene or of the clip, without those which are idle
using TriggerStates = ossia::flat_map<int32_t, TriggerState>;
}
