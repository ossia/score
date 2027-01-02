#pragma once
#include <QDateTime>

namespace Process
{
//! What waits is on and off, everywhere at once
inline constexpr int blink_period = 250;

//! As long as something refreshes the view
inline bool blink()
{
  return (QDateTime::currentMSecsSinceEpoch() / blink_period) % 2 == 0;
}
}
