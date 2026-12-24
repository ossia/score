#pragma once
#include <score_plugin_audio_export.h>

namespace score
{
class AddRemoveList;
class SettingsCommandDispatcher;
}
namespace Audio::Settings
{
class Model;

//! Shows the names that the engine opens in both lists: no name is in both.
SCORE_PLUGIN_AUDIO_EXPORT
void loadPortLists(const Model& m, score::AddRemoveList& in, score::AddRemoveList& out);

//! Saves the names of both lists when one is edited: those that the settings did
//! not have yet depend on the names of the other list.
SCORE_PLUGIN_AUDIO_EXPORT
void editPortLists(
    Model& m, score::AddRemoveList& in, score::AddRemoveList& out,
    score::SettingsCommandDispatcher& disp);
}
