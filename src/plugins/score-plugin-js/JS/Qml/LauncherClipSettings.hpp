#pragma once
#include <Clips/Launcher/LauncherClip.hpp>

#include <QJSValue>
#include <QVariantMap>

namespace JS
{
class EditJsContext;

//! What the settings of a clip of a launcher have which others do not.
QVariantMap launchSettings(const EditJsContext& ctx, const Clips::LauncherClip& clip);
//! Changes those which are given. Returns what is wrong, if anything is.
QString readLaunchSettings(
    const EditJsContext& ctx, const Clips::LauncherClip& clip, const QJSValue& settings,
    Clips::CellPlacement& p);
}
