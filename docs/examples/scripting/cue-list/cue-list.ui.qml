import Score
import QtQuick
import QtQuick.Controls as Controls
import QtQuick.Layouts

// A cue list built out of real boxes of the score.
//
// Each cue is a box of the root scenario carrying a "cue" tag: the list is
// computed from the document, never kept on the side. Every way the document
// changes (a cue added here, a box renamed or deleted in the timeline, an undo,
// a redo) reaches the list through Editor.observe, so there is no refresh
// code and no re-finding of objects by name: handles keep referring to the
// same boxes across undo and redo.
//
// Adding a cue edits the document and is an undo step. Go and Stop only play:
// they go through Editor.launch and Editor.stop, which never touch the undo
// stack.
ScriptUI {
  id: root
  implicitWidth: 360
  implicitHeight: 420

  property var scenario: null
  // {handle, number, name} per cue. Handle properties are read when asked
  // and do not notify, so the view shows a copy that rebuild() refreshes.
  property var cues: []
  // The cue Go played last. It belongs to the performance, not to the
  // document: it is neither saved nor undone.
  property int selected: -1
  property bool playing: false
  property var cueObservers: []

  function rebuild() {
    for(const dispose of cueObservers)
      dispose();
    cueObservers = [];

    const intervals = scenario.children.filter(h => h.type === "Interval");
    const found = intervals
      .filter(h => h.tag("cue") !== undefined)
      .sort((a, b) => a.tag("cue") - b.tag("cue"));
    // Any box may become a cue, or stop being one; a cue may be renumbered or
    // renamed elsewhere.
    for(const itv of intervals)
      cueObservers.push(Editor.observe(itv, "tags", rebuild));
    for(const cue of found)
      cueObservers.push(Editor.observe(cue, "name", rebuild));
    // The cue played last keeps its place when cues come and go around it.
    const current = selected >= 0 && selected < cues.length ? cues[selected].handle : null;
    cues = found.map(h => ({ handle: h, number: h.tag("cue"), name: h.name }));
    selected = current ? cues.findIndex(c => c.handle.equals(current)) : -1;
  }

  function addCue() {
    const number = cues.length ? cues[cues.length - 1].number + 1 : 1;
    // One undo step for the box, its tag and its name.
    Editor.withMacro(() => {
      const box = Editor.handle(Editor.createBox(scenario, (number * 5) + "s", "5s", 0.1 + 0.05 * (number % 10)));
      Editor.setTag(box, "cue", number);
      Editor.setName(box, "Cue " + number);
    });
  }

  // Plays a cue and stops the one that was playing. Editor.launch starts the
  // score first when it is stopped, so the first Go is all it takes.
  function go(index) {
    if(index < 0 || index >= cues.length)
      return;
    if(playing && selected >= 0 && selected < cues.length && selected !== index)
      Editor.stop(cues[selected].handle, { quantize: "now" });
    Editor.launch(cues[index].handle, { quantize: "now" });
    selected = index;
  }

  function goNext() {
    go(selected + 1);
  }

  function stopAll() {
    Editor.stop();
  }

  Component.onCompleted: {
    const top = Editor.handle(Editor.rootInterval());
    scenario = top.processes.find(p => p.type === "Scenario");
    Editor.observe(scenario, "children", rebuild);
    rebuild();
    playing = Editor.isPlaying();
    Editor.observe("playing", p => { playing = p; });
  }

  ColumnLayout {
    anchors.fill: parent
    anchors.margins: 8

    RowLayout {
      Controls.Button { text: "Add cue"; onClicked: root.addCue() }
      Controls.Button { text: "Go"; enabled: root.selected + 1 < root.cues.length; onClicked: root.goNext() }
      Controls.Button { text: "Stop"; enabled: root.playing; onClicked: root.stopAll() }
    }

    ListView {
      Layout.fillWidth: true
      Layout.fillHeight: true
      clip: true
      model: root.cues
      delegate: Rectangle {
        required property var modelData
        required property int index
        width: ListView.view.width
        height: 28
        color: index === root.selected ? "#3a5f8a" : (index % 2 ? "#262626" : "#2e2e2e")
        Text {
          anchors.verticalCenter: parent.verticalCenter
          x: 8
          color: "white"
          text: modelData.number + "  " + modelData.name
        }
        MouseArea {
          anchors.fill: parent
          onDoubleClicked: root.go(index)
        }
      }
    }
  }
}
