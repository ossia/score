import Score
import QtQuick

// The execution half of the cue list has nothing to do: the cues are boxes of
// the score, which plays them itself when cue-list.ui.qml asks for them with
// Editor.launch. Everything that edits or drives the document lives there, on
// the GUI thread: Editor refuses edits from here.
Script {
  tick: function(token, state) { }
}
