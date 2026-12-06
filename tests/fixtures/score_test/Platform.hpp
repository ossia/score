#pragma once
// What the windowing platform lets a test do, asked once the application exists.
#include <QGuiApplication>

namespace score::test
{
//! False on Wayland: the compositor maps a popup only for a client it has sent
//! an input event to, and synthesized events never went through it.
inline bool popups_open_on_synthesized_input()
{
  return !QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

//! False on Wayland, where a client neither sets nor learns where its
//! top-level windows are.
inline bool windows_have_positions()
{
  return !QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}
}
