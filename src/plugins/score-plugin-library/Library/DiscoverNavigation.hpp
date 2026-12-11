#pragma once
#include <QString>
#include <score_plugin_library_export.h>

namespace score { struct GUIApplicationContext; }
namespace Library
{
//! Raise the existing User Library panel. A process key opens its filtered model catalog.
SCORE_PLUGIN_LIBRARY_EXPORT void openDiscover(const score::GUIApplicationContext& ctx,
                                             const QString& factory = {}, const QString& effect = {});
}
