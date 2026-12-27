#pragma once
#include <score/command/Command.hpp>

#include <score_plugin_clips_export.h>

namespace Clips
{
class ClipModel;
SCORE_PLUGIN_CLIPS_EXPORT const CommandGroupKey& CommandFactoryName();
}

template <>
SCORE_PLUGIN_CLIPS_EXPORT const CommandGroupKey&
CommandFactoryName<Clips::ClipModel>();
