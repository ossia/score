// The pads of a note rack with the mouse, as the full view of the process: the
// bank, what a pad has besides its graph, and what is dropped on them.

#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Level.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/ApplicationPlugin.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <Dataflow/HostLayer.hpp>
#include <Scenario/Document/ScenarioDocument/AddressBarWidget.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/ProcessPicker.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Nodal/PortsBlock.hpp>
#include <Nodal/Process.hpp>

#include <score/tools/GainScale.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/actions/ActionManager.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsRectItem>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QImage>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QDirIterator>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/Commands/UserPorts.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneChain.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/graphics/ZoomItem.hpp>

#include <Library/PresetItemModel.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/PadDrop.hpp>
#include <NoteRack/PadEvents.hpp>
#include <NoteRack/PadPorts.hpp>
#include <NoteRack/Presenter.hpp>
#include <NoteRack/Sampler.hpp>
#include <NoteRack/View.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Box.hpp>
#include <score_test/Clipboard.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Movie.hpp>
#include <score_test/NoteRack.hpp>
#include <score_test/Process.hpp>
#include <score_test/Repaints.hpp>
#include <score_test/Signals.hpp>
#include <score_test/TwoProjects.hpp>

#include <algorithm>
#include <functional>

#include <cmath>

using namespace NoteRack;
using namespace score::test::rack;
using score::test::settle;
using Catch::Approx;
using Part = View::Part;

namespace
{
//! Takes sound, gives sound.
const auto half = QStringLiteral(R"_(import Score
Script {
  AudioInlet { id: in1; objectName: "in" }
  AudioOutlet { id: out1; objectName: "out" }
  tick: function(token, state) { }
})_");

auto& cables(const score::Document& doc)
{
  return score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).cables;
}

struct Editor
{
  score::Document& doc;
  Model& m;
  View* view{};
  Presenter* presenter{};

  Editor(score::Document& d, Model& model)
      : doc{d}
      , m{model}
  {
    auto p = score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(doc);
    REQUIRE(p);
    p->setDisplayedProcess(&m);
    score::test::run_events_for(200);
    if(auto d = ossia::get_if<Scenario::CentralProcessDisplay>(&p->display()))
      presenter = dynamic_cast<Presenter*>(d->presenter);
    REQUIRE(presenter);
    for(auto* item : p->view().scene().items())
      if(auto v = dynamic_cast<View*>(item))
        view = v;
    REQUIRE(view);
    // The window gives its size to the view some time after it is there
    QSizeF size;
    for(int same = 0, tries = 0; same < 3 && tries < 100; tries++)
    {
      score::test::run_events_for(50);
      const QSizeF now{view->width(), view->height()};
      same = now == std::exchange(size, now) ? same + 1 : 0;
    }
    presenter->setWidth(1000., 1000.);
    presenter->setHeight(800.);
    // The item that clips it has the size of the window
    auto clip = dynamic_cast<score::EmptyRectItem*>(view->parentItem());
    REQUIRE(clip);
    clip->setRect({0., 0., 1000., 800.});
  }

  void mouse(QEvent::Type t, QPointF pos)
  {
    QGraphicsSceneMouseEvent ev{t};
    ev.setPos(pos);
    ev.setScenePos(view->mapToScene(pos));
    ev.setButton(Qt::LeftButton);
    ev.setButtons(Qt::LeftButton);
    view->scene()->sendEvent(view, &ev);
  }
  void drag(std::vector<QPointF> path)
  {
    mouse(QEvent::GraphicsSceneMousePress, path.front());
    for(std::size_t i = 1; i < path.size(); i++)
      mouse(QEvent::GraphicsSceneMouseMove, path[i]);
    mouse(QEvent::GraphicsSceneMouseRelease, path.back());
    settle();
  }
  QPointF at(View::Hit h) const
  {
    const auto r = view->rect(h);
    REQUIRE(!r.isEmpty());
    // Beside the button of a pad
    return h.part == Part::Pad ? r.topLeft() + QPointF{10., 6.} : r.center();
  }
  QPointF pad(int32_t id) const { return at({Part::Pad, m.pad(id)->note, id}); }
  QPointF note(int n) const { return at({Part::Pad, n}); }
  void click(View::Hit h)
  {
    // An empty place: on its plus
    drag({h.part == Part::Pad && h.pad == 0 ? view->rect(h).center() : at(h)});
  }
  void twice(View::Hit h)
  {
    mouse(QEvent::GraphicsSceneMouseDoubleClick, at(h));
    mouse(QEvent::GraphicsSceneMouseRelease, at(h));
    settle();
  }
  //! What a click opens
  QMenu* popup(View::Hit h)
  {
    click(h);
    score::test::wait_until([] { return QApplication::activePopupWidget(); }, 3000);
    auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    REQUIRE(menu);
    return menu;
  }
  void choose(View::Hit h, const QString& text)
  {
    auto menu = popup(h);
    for(auto act : menu->actions())
      if(act->text() == text)
      {
        act->trigger();
        menu->close();
        settle();
        return;
      }
    menu->close();
    FAIL(text.toStdString());
  }

  //! In the line that is open over the view
  void type(const QString& text, int end = Qt::Key_Return)
  {
    Process::TextEditor* editor{};
    for(auto item : view->childItems())
      if(auto e = dynamic_cast<Process::TextEditor*>(item); e && e->isVisible())
        editor = e;
    REQUIRE(editor);
    editor->line().setText(text);
    QKeyEvent ev{QEvent::KeyPress, end, Qt::NoModifier};
    view->scene()->sendEvent(editor, &ev);
    settle();
  }

  QAction* action(QMenu& menu, QPointF pos, const char* text)
  {
    presenter->fillContextMenu(
        menu, {}, view->mapToScene(pos),
        doc.context()
            .app.applicationPlugin<Process::ApplicationPlugin>()
            .layerContextMenuRegistrar());
    for(auto act : menu.actions())
      if(act->text() == QLatin1String(text))
        return act;
    FAIL("no such action: " << text);
    return nullptr;
  }
  void menu(QPointF pos, const char* text)
  {
    QMenu menu;
    action(menu, pos, text)->trigger();
    settle();
  }

  bool drop(QPointF pos, const QMimeData& mime, QGraphicsItem* on = nullptr)
  {
    const bool pads = !on;
    if(pads)
      on = view;
    const auto send = [&](QEvent::Type t) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(on->mapToScene(pos));
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      ev.setDropAction(Qt::CopyAction);
      ev.setAccepted(false);
      on->scene()->sendEvent(on, &ev);
      return ev.isAccepted();
    };
    if(!send(QEvent::GraphicsSceneDragEnter) && pads)
      return false;
    send(QEvent::GraphicsSceneDragMove);
    send(QEvent::GraphicsSceneDrop);
    settle();
    return true;
  }

  const Nodal::Model& graph(int32_t id) const
  {
    REQUIRE(m.pad(id));
    auto g = qobject_cast<const Nodal::Model*>(m.graph(*m.pad(id)));
    REQUIRE(g);
    return *g;
  }
  //! Besides its inputs and outputs.
  std::vector<const Process::ProcessModel*> inside(int32_t id) const
  {
    std::vector<const Process::ProcessModel*> res;
    auto& g = graph(id);
    for(auto& child : g.nodes)
      if(!g.ownsChild(child))
        res.push_back(&child);
    return res;
  }
  int commands() const { return doc.commandStack().size(); }

  //! What the pads look like there.
  QImage picture(QRectF r) const
  {
    QImage res{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
    res.fill(Qt::black);
    QPainter p{&res};
    view->scene()->render(&p, res.rect(), view->mapRectToScene(r), Qt::IgnoreAspectRatio);
    return res;
  }
};

void js(QMimeData& mime, const QString& script)
{
  Process::ProcessData data;
  data.key = js_key;
  data.customData = script;
  Mime<Process::ProcessData>::Serializer{mime}.serialize(data);
}

//! What a cable from this one goes to, and how many there are.
std::pair<const QObject*, int>
after(const Process::ProcessModel& p, PortType type, const score::Document& doc)
{
  std::pair<const QObject*, int> res{};
  for(auto out : padPorts(p).of(type))
    for(auto& c : out->cables())
    {
      res.first = c.find(doc.context()).sink().find(doc.context()).parent();
      res.second++;
    }
  return res;
}

template <typename F>
void in_editor(F&& f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    f(*doc, make_rack(*doc));
  });
}

void undo_all_and_back(score::Document& doc, Model& m, int from)
{
  auto& stack = doc.commandStack();
  const auto pads = m.pads();
  const auto nodes = m.nodes.size();
  const auto links = cables(doc).size();
  while(stack.currentIndex() > from)
    stack.undo();
  settle();
  while(stack.canRedo())
    stack.redo();
  settle();
  CHECK(m.pads() == pads);
  CHECK(m.nodes.size() == nodes);
  CHECK(cables(doc).size() == links);
}

QString wav(const QTemporaryDir& dir, const QString& name)
{
  const auto path = dir.filePath(name);
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  QDataStream s{&f};
  s.setByteOrder(QDataStream::LittleEndian);
  const uint32_t frames = 4800;
  f.write("RIFF");
  s << uint32_t(36 + frames * 2);
  f.write("WAVEfmt ");
  s << uint32_t(16) << uint16_t(1) << uint16_t(1) << uint32_t(48000) << uint32_t(96000)
    << uint16_t(2) << uint16_t(16);
  f.write("data");
  s << uint32_t(frames * 2);
  for(uint32_t i = 0; i < frames; i++)
    s << int16_t(i % 100 * 100);
  return path;
}

const Process::ProcessModel* sourceOf(const Model& m, int32_t pad)
{
  const auto graph = qobject_cast<const Nodal::Model*>(m.graph(*m.pad(pad)));
  REQUIRE(graph);
  REQUIRE(m.pad(pad)->source);
  return &graph->nodes.at(*m.pad(pad)->source);
}

class ScriptSampler final : public PadSampler
{
  SCORE_CONCRETE("0d0b63f2-2c42-4a19-8a2c-30f0b7a2f0aa")
public:
  bool isThere(const score::ApplicationContext&) const override { return true; }
  bool takes(const QString& file) const override { return file.endsWith("wav"); }
  Process::ProcessModel* make(
      Scenario::Command::Macro& m, const Process::ProcessModel& graph,
      const QString& file, QPointF pos, const score::DocumentContext&) const override
  {
    files.push_back(file);
    if(broken)
      return nullptr;
    const auto p = m.createChildProcess(
        graph, js_key,
        pitched ? bell(0.5).replace(
            "Script {", "Script {\n  IntSpinBox { objectName: \"root\"; min: 0; max: 127; init: 38 }")
                : bell(0.5),
        pos);
    if(p)
      m.submit(new Scenario::Command::ChangeElementName<Process::ProcessModel>{
          *p, prefix + QFileInfo{file}.completeBaseName()});
    return p;
  }
  bool made(const Process::ProcessModel& p) const override
  {
    return p.metadata().getName().startsWith(prefix);
  }
  void load(
      Scenario::Command::Macro& m, const Process::ProcessModel& p, const QString& file,
      const score::DocumentContext&) const override
  {
    files.push_back(file);
    m.submit(new Scenario::Command::ChangeElementName<Process::ProcessModel>{
        p, prefix + QFileInfo{file}.completeBaseName()});
  }
  static inline const QString prefix = QStringLiteral("sampler ");
  Process::ControlInlet* rootNote(const Process::ProcessModel& p) const override
  {
    for(auto in : p.inlets())
      if(auto root = qobject_cast<Process::IntSpinBox*>(in))
        return root;
    return nullptr;
  }
  //! It plays one sound for each note, from this one on
  bool pitched{};
  mutable std::vector<QString> files;
  bool broken{};
};
}

TEST_CASE("Note rack view: every note is in one bank", "[noterack][ui]")
{
  std::array<int, 128> seen{};
  for(int b = 0; b < banks; b++)
    for(int i = 0; i < 16; i++)
    {
      seen[noteOf(b, i)]++;
      CHECK(bankOf(noteOf(b, i)) == b);
    }
  CHECK(ossia::all_of(seen, [](int n) { return n == 1; }));
  CHECK(noteOf(2, 0) == 36);
}

TEST_CASE("Note rack editor: a pad says what goes in and out of it", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto empty = addPad(m, -1, 37, dc);
    Editor e{doc, m};
    const auto circles = [&](int32_t pad, PortType type) {
      // A port and the selection border can have the same color.
      const auto line = e.view->rect({Part::PadPort, m.pad(pad)->note, pad});
      REQUIRE(!line.isEmpty());
      return score::test::port_pixels(*e.view, line, type);
    };
    REQUIRE(e.view->rect({Part::Pad, 36, a}).height() >= 32.);
    CHECK(circles(a, PortType::Midi) > 0);
    CHECK(circles(a, PortType::Audio) > 0);
    CHECK(circles(a, PortType::Texture) == 0);
    for(auto type : outputTypes)
    {
      CAPTURE(type);
      CHECK(circles(empty, type) == 0);
    }

    QGraphicsSceneHoverEvent over{QEvent::GraphicsSceneHoverMove};
    over.setPos(e.pad(a));
    e.view->scene()->sendEvent(e.view, &over);
    CHECK(e.view->toolTip().contains("Hears: MIDI. Gives: Audio"));

    e.click({Part::Pad, 36, a});
    const auto bar = [&](PortType type) {
      return score::test::port_pixels(*e.view, e.view->rect({Part::Outlets}), type);
    };
    CHECK(bar(PortType::Midi) > 0);
    CHECK(bar(PortType::Audio) > 0);
    CHECK(bar(PortType::Texture) == 0);

    // The name first, then its buttons, then the ports
    int with_ports = 0, with_buttons = 0;
    for(int length = 1; length < 80; length += 2)
    {
      auto pad = *m.pad(a);
      pad.name = QString(length, 'n');
      setPad(m, pad, dc);
      CAPTURE(length);
      const auto mute = e.view->rect({Part::PadMute, 36, a});
      if(circles(a, PortType::Audio) > 0)
      {
        CHECK(!mute.isEmpty());
        with_ports = length;
      }
      if(!mute.isEmpty())
      {
        const auto name
            = QFontMetricsF{score::Skin::instance().Medium8Pt}.horizontalAdvance(pad.name);
        CHECK(e.view->rect({Part::Pad, 36, a}).x() + 7. + name <= mute.x());
        with_buttons = length;
      }
    }
    CHECK(with_ports > 0);
    CHECK(with_buttons > with_ports);
    CHECK(with_buttons < 79);
    CHECK(circles(a, PortType::Midi) == 0);
    CHECK(circles(a, PortType::Audio) == 0);
  });
}

TEST_CASE("Note rack editor: whether the images of a pad start at each hit", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto shader = Key::fromString(QString{"74ca45ff-92c9-44a0-8f1a-754dea05ee1b"});
    const auto sound = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto image = addPad(m, -1, 37, shader, {}, dc);
    REQUIRE(image);
    Editor e{doc, m};
    const auto entry = "Its images follow the time of the score";
    {
      QMenu menu;
      const auto acts = [&] {
        e.action(menu, e.pad(sound), "Mute");
        return menu.actions();
      }();
      CHECK(ossia::none_of(acts, [&](auto act) { return act->text() == QLatin1String(entry); }));
    }
    CHECK(!m.pad(image)->runsFreely);
    {
      QMenu menu;
      CHECK(!e.action(menu, e.pad(image), entry)->isChecked());
    }
    e.menu(e.pad(image), entry);
    CHECK(m.pad(image)->runsFreely);
    {
      QMenu menu;
      CHECK(e.action(menu, e.pad(image), entry)->isChecked());
    }
    doc.commandStack().undo();
    CHECK(!m.pad(image)->runsFreely);
  });
}

TEST_CASE("Note rack editor: pads and their settings", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const int start = stack.currentIndex();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 42, js_key, bell(0.25), dc);
    Editor e{doc, m};

    for(auto id : {a, b})
    {
      CHECK(e.view->hit(e.pad(id)) == View::Hit{Part::Pad, m.pad(id)->note, id});
      const View::Hit mute{Part::PadMute, m.pad(id)->note, id};
      CHECK(e.view->hit(e.at(mute)) == mute);
    }
    for(auto part : {Part::Split, Part::Color, Part::Name, Part::Note, Part::UpTo,
                     Part::Cuts, Part::Sends, Part::Gate, Part::Outlets, Part::Menu})
      CHECK(e.view->hit(e.at({part})) == View::Hit{part});
    // The lowest note at the bottom left
    CHECK(e.note(36).y() > e.note(48).y());
    CHECK(e.note(36).x() < e.note(39).x());

    e.view->selectPad(a);
    REQUIRE(e.presenter->graphPresenter());
    CHECK(&e.presenter->graphPresenter()->model() == &e.graph(a));
    int n = e.commands();
    e.click({Part::Pad, 42, b});
    CHECK(e.view->selectedPad() == b);
    REQUIRE(e.presenter->graphPresenter());
    CHECK(&e.presenter->graphPresenter()->model() == &e.graph(b));
    CHECK(e.view->message().isEmpty());
    CHECK(e.commands() == n);

    e.click({Part::PadMute, 36, a});
    CHECK(m.pad(a)->mute);
    CHECK(e.view->selectedPad() == a);
    e.click({Part::PadSolo, 42, b});
    CHECK(e.view->selectedPad() == b);
    CHECK(m.pad(b)->solo);
    QGraphicsSceneHoverEvent over{QEvent::GraphicsSceneHoverMove};
    over.setPos(e.at({Part::Gate}));
    e.view->scene()->sendEvent(e.view, &over);
    CHECK(e.view->toolTip().startsWith("Hold"));
    e.choose({Part::Gate}, "Toggle");
    CHECK(m.pad(b)->gate == Gate::Toggle);
    CHECK(e.view->toolTip().startsWith("Toggle"));
    e.choose({Part::Cuts}, "Itself");
    CHECK(m.pad(b)->cutsItself);
    CHECK(e.commands() == n + 4);

    // One command for all of a gesture
    n = e.commands();
    const auto vol = e.at({Part::PadVolume, 42, b});
    e.drag({vol, vol - QPointF{5., 0.}, vol - QPointF{20., 0.}});
    CHECK(m.pad(b)->volume < 1.f);
    CHECK(e.commands() == n + 1);
    const auto pan = e.view->rect({Part::PadPan, 42, b});
    e.drag({pan.center(), pan.center() + QPointF{200., 0.}});
    CHECK(m.pad(b)->pan == Approx(1.).margin(0.02));
    CHECK(e.commands() == n + 2);
    // Its own note until another one is chosen
    REQUIRE(m.pad(b)->sentNote() == 42);
    const auto sends = e.at({Part::Sends});
    e.click({Part::Sends});
    CHECK_FALSE(m.pad(b)->sends);
    e.drag({sends, sends - QPointF{0., 6.}, sends - QPointF{0., 18.}});
    CHECK(m.pad(b)->sends == 45);
    CHECK(e.commands() == n + 3);
    e.twice({Part::Sends});
    CHECK_FALSE(m.pad(b)->sends);
    CHECK(e.commands() == n + 4);
    stack.undo();
    CHECK(m.pad(b)->sends == 45);
    // The pad is followed to its bank
    const auto note = e.at({Part::Note});
    e.drag({note, note - QPointF{0., 60.}, note - QPointF{0., 120.}});
    CHECK(m.pad(b)->note == 62);
    CHECK(e.view->bank() == 3);
    stack.undo();
    CHECK(m.pad(b)->note == 42);
    e.click({Part::Bank, 2});
    CHECK(e.view->bank() == 2);

    {
      QMenu menu;
      auto cuts = e.action(menu, e.pad(b), "Cuts")->menu();
      REQUIRE(cuts);
      QAction* first{};
      for(auto act : cuts->actions())
        if(act->text().startsWith("C2"))
          first = act;
      REQUIRE(first);
      first->trigger();
      CHECK(m.pad(b)->cuts == std::vector{a});
      first->trigger();
      CHECK(m.pad(b)->cuts.empty());
      first->trigger();
      auto colors = e.action(menu, e.pad(b), "Color")->menu();
      REQUIRE(colors);
      REQUIRE(colors->actions().size() > 2);
      colors->actions()[2]->trigger();
      CHECK(m.pad(b)->color != score::ColorRef{});
    }

    CHECK(!m.outletList().own(b, PortType::Audio));
    e.choose({Part::Outlets}, mainOutletName(PortType::Audio));
    CHECK(m.outletList().own(b, PortType::Audio));
    e.choose({Part::Outlets}, mainOutletName(PortType::Audio));
    CHECK(!m.outletList().own(b, PortType::Audio));

    e.choose({Part::Menu}, "Duplicate the pad");
    REQUIRE(m.pads().size() == 3);
    const auto c = e.view->selectedPad();
    CHECK(c != b);
    CHECK(m.pad(c)->note == 43);
    CHECK(m.pad(c)->cutsItself);
    CHECK(e.inside(c).size() == 1);
    // What is dropped on the copy has to find what it replaces
    CHECK(sourcesOf(m, *m.pad(c), dc) == e.inside(c));
    CHECK(m.pad(c)->source == e.inside(c)[0]->id());

    e.choose({Part::Menu}, "Remove the pad");
    CHECK(m.pads().size() == 2);
    CHECK(m.nodes.size() == 2);
    CHECK(e.view->selectedPad() == 0);

    undo_all_and_back(doc, m, start);
  });
}

TEST_CASE("Note rack editor: the sign of a port of a pad selects it", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, echo, dc);
    const auto b = addPad(m, -1, 38, js_key, echo, dc);
    addPadOutlet(m, b, PortType::Midi, dc);
    Editor e{doc, m};
    std::vector<int32_t> played;
    e.view->actions.play = [&](int32_t id, uint8_t) { played.push_back(id); };
    const int n = e.commands();
    for(const auto id : {a, b})
    {
      const auto r = e.view->rect({Part::Pad, m.pad(id)->note, id});
      std::vector<const Process::Port*> found;
      std::vector<QPointF> places;
      for(double x = r.left(); x < r.right(); x += 1.)
        if(const QPointF at{x, r.y() + 9.}; e.view->hit(at).part == Part::PadPort)
          if(const auto port = e.view->portAt(at); found.empty() || found.back() != port)
          {
            found.push_back(port);
            places.push_back(at + QPointF{3., 0.});
          }
      REQUIRE(found.size() == 2);
      CHECK(found[0] == m.inlet.get());
      CHECK(found[1] == m.outletList().of(id, PortType::Midi));
      for(int i = 0; i < 2; i++)
      {
        e.drag({places[i]});
        const auto selected = dc.selectionStack.currentSelection();
        REQUIRE(selected.size() == 1);
        CHECK(selected.contains(found[i]));
      }
      CHECK(e.view->selectedPad() == id);
    }
    CHECK(m.outletList().of(a, PortType::Midi) != m.outletList().of(b, PortType::Midi));
    CHECK(played.empty());
    CHECK(e.commands() == n);
    e.click({Part::Pad, 36, a});
    CHECK(!played.empty());
  });
}

TEST_CASE("Note rack editor: a pad is taken to another note", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 42, js_key, bell(0.25), dc);
    for(auto [id, name] : {std::pair{a, "Kick"}, std::pair{b, "Hat"}})
    {
      auto p = *m.pad(id);
      p.name = name;
      setPad(m, p, dc);
    }
    Editor e{doc, m};
    const int n = e.commands();

    e.drag({e.pad(a), e.pad(a) + QPointF{10., 0.}, e.note(38), e.pad(b)});
    CHECK(m.pad(a)->note == 42);
    CHECK(m.pad(b)->note == 36);
    CHECK(e.commands() == n + 1);
    CHECK(e.view->message().isEmpty());

    e.drag({e.pad(a), e.pad(a) + QPointF{10., 0.}, e.note(48)});
    CHECK(m.pad(a)->note == 48);
    CHECK(m.pad(b)->note == 36);
    CHECK(e.view->message().isEmpty());

    // A small move is a click, and back to where it was is nothing
    e.drag({e.pad(a), e.pad(a) + QPointF{3., 0.}});
    e.drag({e.pad(a), e.note(38), e.pad(a)});
    CHECK(m.pad(a)->note == 48);
    CHECK(e.commands() == n + 2);
    doc.commandStack().undo();
    doc.commandStack().undo();
    CHECK(m.pad(a)->note == 36);
    CHECK(m.pad(b)->note == 42);
  });
}

TEST_CASE(
    "Note rack editor: the mouse plays each pad that it goes over",
    "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 37, js_key, bell(0.25), dc);
    Editor e{doc, m};
    using Played = std::vector<std::pair<int32_t, bool>>;
    Played played;
    e.view->actions.play
        = [&](int32_t id, uint8_t v) { played.emplace_back(id, v > 0); };
    const auto body = [&](int note, int32_t id) {
      return e.view->rect({Part::Pad, note, id}).center();
    };
    const auto seen = [&] { return std::exchange(played, {}); };
    const int n = e.commands();

    e.mouse(QEvent::GraphicsSceneMousePress, body(36, a));
    CHECK(seen() == Played{{a, true}});
    e.mouse(QEvent::GraphicsSceneMouseMove, body(36, a) + QPointF{20., 0.});
    CHECK(seen().empty());
    e.mouse(QEvent::GraphicsSceneMouseMove, body(37, b));
    CHECK(seen() == Played{{a, false}, {b, true}});
    // Over the name of another as well
    e.mouse(QEvent::GraphicsSceneMouseMove, e.pad(a));
    CHECK(seen() == Played{{b, false}, {a, true}});
    e.mouse(QEvent::GraphicsSceneMouseMove, body(38, 0));
    CHECK(seen() == Played{{a, false}});
    e.mouse(QEvent::GraphicsSceneMouseMove, body(37, b));
    CHECK(seen() == Played{{b, true}});
    e.mouse(QEvent::GraphicsSceneMouseMove, {-50., -50.});
    CHECK(seen() == Played{{b, false}});
    e.mouse(QEvent::GraphicsSceneMouseMove, body(37, b));
    seen();
    e.mouse(QEvent::GraphicsSceneMouseRelease, body(37, b));
    CHECK(seen() == Played{{b, false}});
    CHECK(m.pad(a)->note == 36);
    CHECK(m.pad(b)->note == 37);
    CHECK(e.commands() == n);

    // The mouse is taken away
    e.mouse(QEvent::GraphicsSceneMousePress, body(36, a));
    e.mouse(QEvent::GraphicsSceneMouseMove, body(37, b));
    seen();
    QEvent ungrab{QEvent::UngrabMouse};
    e.view->scene()->sendEvent(e.view, &ungrab);
    CHECK(seen() == Played{{b, false}});
    CHECK(!e.view->inGesture());

    // By its name, it moves
    e.drag({e.pad(a), e.note(40)});
    CHECK(m.pad(a)->note == 40);
    CHECK(seen() == Played{{a, true}, {a, false}});
  });
}

TEST_CASE(
    "Note rack editor: the line of the name of a pad is lighter",
    "[noterack][ui][gui][paint]")
{
  in_editor([](score::Document& doc, Model& m) {
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), doc.context());
    Editor e{doc, m};
    e.view->selectPad(0);
    const auto r = e.view->rect({Part::Pad, 36, a});
    const auto at = [&](double y) {
      return e.picture({r.right() - 6., r.y() + y, 2., 2.}).pixelColor(0, 0).lightness();
    };
    CHECK(at(8.) > at(30.));
  });
}

TEST_CASE("Note rack editor: processes are dropped on pads", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    Editor e{doc, m};
    const int start = stack.currentIndex();
    QMimeData ringing, effect, quiet;
    js(ringing, bell(0.5));
    js(quiet, bell(0.25));
    js(effect, half);

    int n = e.commands();
    REQUIRE(e.drop(e.note(40), ringing));
    REQUIRE(m.pads().size() == 1);
    CHECK(e.commands() == n + 1);
    const auto a = m.pads()[0].id;
    CHECK(m.pad(a)->note == 40);
    CHECK(e.view->selectedPad() == a);
    REQUIRE(e.inside(a).size() == 1);
    const auto first = e.inside(a)[0]->id();
    CHECK(m.pad(a)->source == first);

    const auto apart = [&] {
      const auto right = Scenario::nodeRect(*e.inside(a)[0], dc).right();
      return ossia::all_of(e.graph(a).nodes, [&](auto& child) {
        return !e.graph(a).ownsChild(child) || child.inlets().empty()
               || child.position().x() > right;
      });
    };
    CHECK(apart());
    for(auto& child : e.graph(a).nodes)
      if(e.graph(a).ownsChild(child) && !child.inlets().empty())
        const_cast<Process::ProcessModel&>(child).setPosition({150., 40.});
    CHECK(!apart());
    REQUIRE(e.drop(e.pad(a), quiet));
    REQUIRE(e.inside(a).size() == 1);
    CHECK(apart());
    stack.undo();

    // An effect goes after it
    REQUIRE(e.drop(e.pad(a), effect));
    REQUIRE(m.pads().size() == 1);
    REQUIRE(e.inside(a).size() == 2);
    CHECK(m.pad(a)->source == first);
    const auto fx = e.inside(a)[0]->id() == first ? e.inside(a)[1] : e.inside(a)[0];
    const auto source = [&] { return sourcesOf(m, *m.pad(a), dc); };
    REQUIRE(source().size() == 1);
    CHECK(after(*source()[0], PortType::Audio, doc) == std::pair<const QObject*, int>{fx, 1});

    // Another source takes its place, its settings and its effects stay
    auto p = *m.pad(a);
    p.volume = 0.5f;
    p.cutsItself = true;
    setPad(m, p, dc);
    n = e.commands();
    const auto links = cables(doc).size();
    REQUIRE(e.drop(e.pad(a), quiet));
    CHECK(e.commands() == n + 1);
    CHECK(m.pads().size() == 1);
    CHECK(m.pad(a)->volume == 0.5f);
    CHECK(m.pad(a)->cutsItself);
    REQUIRE(e.inside(a).size() == 2);
    CHECK(ossia::contains(e.inside(a), fx));
    REQUIRE(source().size() == 1);
    CHECK(source()[0]->id() != first);
    CHECK(source()[0] != fx);
    CHECK(cables(doc).size() == links);
    CHECK(after(*source()[0], PortType::Audio, doc) == std::pair<const QObject*, int>{fx, 1});
    CHECK(after(*source()[0], PortType::Message, doc).second == 1);
    CHECK(padPorts(*source()[0]).notes->cables().size() == 1);
    stack.undo();
    REQUIRE(source().size() == 1);
    CHECK(source()[0]->id() == first);
    CHECK(cables(doc).size() == links);
    stack.redo();
    settle();

    // On the graph under the pads: in it, and no new pad
    Dataflow::HostView* under{};
    for(auto item : e.view->scene()->items())
      if(auto v = dynamic_cast<Dataflow::HostView*>(item);
         v && v->presenter() == e.presenter->graphPresenter())
        under = v;
    REQUIRE(under);
    REQUIRE(e.drop({under->width() - 30., under->height() - 30.}, effect, under));
    CHECK(m.pads().size() == 1);
    CHECK(m.nodes.size() == 1);
    CHECK(e.inside(a).size() == 3);
    {
      const auto saved = fx->savePreset();
      QMimeData preset;
      preset.setData(score::mime::processpreset(), saved.toJson());
      e.drop({30., under->height() - 30.}, preset, under);
      CHECK(m.pads().size() == 1);
      REQUIRE(e.inside(a).size() == 4);
      // The two of before, and the one of the preset
      CHECK(std::ranges::count_if(e.inside(a), [&](auto p) {
        return p->savePreset().data == fx->savePreset().data;
      }) == 3);
    }

    // On the banks, or on the node of the rack: a new one
    REQUIRE(e.drop(e.at({Part::Bank, 2}), ringing));
    REQUIRE(m.pads().size() == 2);
    CHECK(m.pads()[1].note == 36);
    auto factory
        = dc.app.interfaces<Process::LayerFactoryList>().get(
            Metadata<ConcreteKey_k, Model>::get());
    REQUIRE(factory);
    CHECK(factory->dropOnNode(m, ringing, dc));
    REQUIRE(m.pads().size() == 3);
    CHECK(m.pads()[2].note == 37);
    // All of a rack is not a pad
    QMimeData whole;
    whole.setData(score::mime::processpreset(), m.savePreset().toJson());
    CHECK(!factory->dropOnNode(m, whole, dc));

    // A preset
    QMimeData preset;
    preset.setData(
        score::mime::processpreset(), source()[0]->savePreset().toJson());
    REQUIRE(e.drop(e.note(45), preset));
    REQUIRE(m.pads().size() == 4);
    CHECK(m.pads()[3].note == 45);
    CHECK(e.inside(m.pads()[3].id).size() == 1);

    // A pad without a graph gets one
    const auto empty = addPad(m, -1, 47, dc);
    REQUIRE(e.drop(e.pad(empty), ringing));
    CHECK(e.inside(empty).size() == 1);
    CHECK(m.pad(empty)->source == e.inside(empty)[0]->id());

    // The process of another place moves
    auto elsewhere = score::test::add_process(
        doc, QString::fromUtf8(score::uuids::toByteArray(js_key.impl())), bell(0.5));
    REQUIRE(elsewhere);
    QMimeData moving;
    {
      JSONReader json;
      json.stream.StartObject();
      Process::copyProcess(json, *elsewhere);
      json.obj["Path"] = score::IDocument::path(*elsewhere);
      json.obj["Duration"] = elsewhere->duration().msec();
      json.stream.EndObject();
      moving.setData(score::mime::layerdata(), json.toByteArray());
    }
    auto& itv = score::test::base_interval(doc);
    const auto before = itv.processes.size();
    REQUIRE(e.drop(e.note(50), moving));
    CHECK(itv.processes.size() == before - 1);
    REQUIRE(m.pads().size() == 6);
    CHECK(m.pads()[5].note == 50);
    CHECK(padPorts(*e.inside(m.pads()[5].id).at(0)).notes->cables().size() == 1);

    undo_all_and_back(doc, m, start);

    // The box it was alone in goes with it when it was dragged by its slot
    const auto pad = [&](const QMimeData& mime) {
      const bool res = e.drop(e.note(51), mime);
      settle();
      return res;
    };
    CHECK(score::test::box_stays(
        doc, score::test::box_with_process(doc, js_key, bell(0.5)), false, pad));
    CHECK_FALSE(score::test::box_stays(
        doc, score::test::box_with_process(doc, js_key, bell(0.5), "Intro"), true, pad));
  });
}

TEST_CASE("Note rack editor: a pad is saved in the library, and dropped", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    Editor e{doc, m};
    QMimeData ringing, effect;
    js(ringing, bell(0.5));
    js(effect, half);
    REQUIRE(e.drop(e.note(40), ringing));
    REQUIRE(e.drop(e.note(42), effect));
    const auto a = m.pads()[0].id, b = m.pads()[1].id;
    REQUIRE(e.drop(e.pad(a), effect));
    REQUIRE(e.inside(a).size() == 2);
    auto p = *m.pad(a);
    p.name = "Kick";
    p.volume = 0.5f;
    p.cuts = {b};
    p.color = score::ColorRef::ColorFromString("Warn1").value();
    setPad(m, p, dc);
    p = *m.pad(b);
    p.cuts = {a};
    setPad(m, p, dc);
    addPadOutlet(m, b, PortType::Audio, dc);

    QTemporaryDir dir;
    auto& lib = dc.app.settings<Library::Settings::Model>();
    const auto before = lib.getRootPath();
    lib.setRootPath(dir.path());
    e.menu(e.pad(a), "Save the pad in the library");
    const QDir folder{lib.getUserPresetsPath() + "/"
                      + static_cast<const Process::ProcessModel&>(m).prettyShortName()};
    QFile saved{folder.filePath("Kick.scp")};
    REQUIRE(saved.open(QIODevice::ReadOnly));
    const auto json = saved.readAll();
    lib.setRootPath(before);

    QMimeData mime;
    mime.setData(score::mime::processpreset(), json);
    const int from = stack.currentIndex();
    const auto links = cables(doc).size();

    // On a note without a pad: a new one there
    int n = e.commands();
    REQUIRE(e.drop(e.note(45), mime));
    CHECK(e.commands() == n + 1);
    REQUIRE(m.pads().size() == 3);
    const auto c = m.pads()[2].id;
    CHECK(m.pad(c)->note == 45);
    CHECK(m.pad(c)->name == "Kick");
    CHECK(m.pad(c)->volume == 0.5f);
    CHECK(m.pad(c)->color == m.pad(a)->color);
    CHECK(m.pad(c)->cuts.empty());
    CHECK(e.inside(c).size() == 2);
    CHECK(m.graph(*m.pad(c)) != m.graph(*m.pad(a)));
    CHECK(sourceOf(m, c)->parent() == m.graph(*m.pad(c)));
    CHECK(cables(doc).size() > links);
    undo_all_and_back(doc, m, from);

    // On a pad: in its place
    n = e.commands();
    REQUIRE(e.drop(e.pad(b), mime));
    CHECK(e.commands() == n + 1);
    REQUIRE(m.pads().size() == 3);
    CHECK(m.pad(b)->note == 42);
    CHECK(m.pad(b)->name == "Kick");
    CHECK(m.pad(b)->cuts == std::vector{a});
    CHECK(m.pad(a)->cuts == std::vector{b});
    CHECK(e.inside(b).size() == 2);
    CHECK(m.outletList().own(b, PortType::Audio));
    CHECK(m.nodes.size() == 3);
    undo_all_and_back(doc, m, from);
    while(stack.currentIndex() > from)
      stack.undo();
    CHECK(e.inside(b).size() == 1);
    CHECK(m.nodes.size() == 2);
    CHECK(cables(doc).size() == links);
  });
}

TEST_CASE("Note rack editor: a pad is dragged to the library", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 40, js_key, bell(0.5), dc);
    auto p = *m.pad(a);
    p.name = "Kick";
    setPad(m, p, dc);
    Editor e{doc, m};
    const int n = e.commands();

    // Out of the window, and not only out of the pads
    std::vector<int32_t> out;
    e.view->actions.dragOut = [&](int32_t id) { out.push_back(id); };
    const auto viewport = e.view->scene()->views().front()->viewport();
    const auto send = [&](QEvent::Type t, QPointF pos, QPoint in_window) {
      QGraphicsSceneMouseEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(e.view->mapToScene(pos));
      ev.setScreenPos(viewport->mapToGlobal(in_window));
      ev.setWidget(viewport);
      ev.setButton(Qt::LeftButton);
      ev.setButtons(Qt::LeftButton);
      e.view->scene()->sendEvent(e.view, &ev);
    };
    const auto from = e.pad(a);
    send(QEvent::GraphicsSceneMousePress, from, {50, 50});
    send(QEvent::GraphicsSceneMouseMove, from + QPointF{20., 0.}, {70, 50});
    send(QEvent::GraphicsSceneMouseMove, {-20., from.y()}, {5, 50});
    CHECK(out.empty());
    send(QEvent::GraphicsSceneMouseMove, {-200., from.y()}, {-40, 50});
    CHECK(out == std::vector{a});
    CHECK(!e.view->inGesture());
    send(QEvent::GraphicsSceneMouseMove, {-300., from.y()}, {-90, 50});
    CHECK(out.size() == 1);
    CHECK(m.pad(a)->note == 40);
    CHECK(e.commands() == n);

    // As with the menu
    QTemporaryDir dir;
    auto& lib = dc.app.settings<Library::Settings::Model>();
    const auto before = lib.getRootPath();
    lib.setRootPath(dir.path());
    const auto mime = e.presenter->padPreset(a);
    REQUIRE(mime);
    Library::PresetItemModel presets{score::GUIAppContext(), nullptr};
    CHECK(presets.canDropMimeData(mime.get(), Qt::CopyAction, -1, -1, {}));
    CHECK(presets.dropMimeData(mime.get(), Qt::CopyAction, -1, -1, {}));
    QStringList found;
    QDirIterator it{lib.getUserPresetsPath(), {"*.scp"}, QDir::Files, QDirIterator::Subdirectories};
    while(it.hasNext())
      found.push_back(it.next());
    lib.setRootPath(before);
    REQUIRE(found.size() == 1);
    CHECK(QFileInfo{found[0]}.completeBaseName() == "Kick");
    const auto saved = Process::Preset::fromFile(
        dc.app.interfaces<Process::ProcessFactoryList>(), found[0]);
    REQUIRE(saved);
    CHECK(isPadPreset(*saved));
    CHECK(e.presenter->padPreset(1234) == nullptr);
  });
}

TEST_CASE("Note rack: a graph made by hand asks what is replaced", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    REQUIRE(insertInPad(m, a, js_key, echo, dc));
    auto p = *m.pad(a);
    p.source = {};
    setPad(m, p, dc);
    const auto graph = qobject_cast<Nodal::Model*>(m.graph(*m.pad(a)));
    const auto sources = sourcesOf(m, *m.pad(a), dc);
    REQUIRE(sources.size() == 2);
    const auto size = graph->nodes.size();
    const int n = doc.commandStack().size();

    QMimeData mime;
    js(mime, bell(0.25));
    std::optional<int> answer;
    int asked = 0;
    const auto drop = [&] {
      dropOnPads(m, {.pad = a}, mime, dc, {.chooseSource = [&](auto& from) {
        CHECK(from == sources);
        asked++;
        return answer;
      }});
    };
    drop();
    CHECK(asked == 1);
    CHECK(doc.commandStack().size() == n);
    answer = 1;
    const auto left = sources[0]->id(), gone = sources[1]->id();
    drop();
    CHECK(graph->nodes.size() == size);
    CHECK(graph->nodes.find(left) != graph->nodes.end());
    CHECK(graph->nodes.find(gone) == graph->nodes.end());
    doc.commandStack().undo();
    answer = -1;
    const auto again = sourcesOf(m, *m.pad(a), dc);
    dropOnPads(m, {.pad = a}, mime, dc, {.chooseSource = [&](auto&) { return answer; }});
    CHECK(graph->nodes.size() == size + 1);
  });
}

TEST_CASE("Note rack: sounds are dropped on pads", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    QTemporaryDir dir;
    QMimeData mime;
    const QStringList files{wav(dir, "kick.wav"), wav(dir, "snare.wav"), wav(dir, "hat.wav")};
    mime.setUrls(
        {QUrl::fromLocalFile(files[0]), QUrl::fromLocalFile(files[1]),
         QUrl::fromLocalFile(files[2])});

    addPad(m, -1, 41, js_key, bell(0.5), dc);
    const auto a = addPad(m, -1, 40, js_key, bell(0.5), dc);
    REQUIRE(insertInPad(m, a, js_key, half, dc));
    Editor e{doc, m};
    const int n = e.commands();
    const auto pads = m.pads();

    // Nothing here plays them: it says so, and leaves all as it was
    if(!dc.app.interfaces<PadSamplerList>().find(files[0], dc.app))
    {
      REQUIRE(e.drop(e.pad(a), mime));
      CHECK(e.view->message().contains("Synthimi"));
      CHECK(m.pads() == pads);
      CHECK(e.commands() == n);
    }

    ScriptSampler sampler;
    int32_t first{};
    dropOnPads(
        m, {.pad = a}, mime, dc,
        {.made = [&](int32_t id) { first = id; }, .sampler = &sampler});
    CHECK(first == a);
    CHECK(e.commands() == n + 1);
    CHECK(sampler.files == std::vector<QString>(files.begin(), files.end()));
    REQUIRE(m.pads().size() == 3);
    const auto b = m.pads()[0].id;
    CHECK(m.pad(a)->note == 40);
    CHECK(m.pad(b)->note == 41);
    CHECK(m.pads()[2].note == 42);
    for(auto id : {a, b, m.pads()[2].id})
      CHECK(!m.pad(id)->sends);
    CHECK(e.inside(a).size() == 2);
    CHECK(e.inside(b).size() == 1);
    CHECK(e.inside(m.pads()[2].id).size() == 1);

    // One that cannot be made leaves nothing, and says so
    sampler.broken = true;
    const auto filled = m.pads();
    int told = 0;
    dropOnPads(
        m, {.note = 60}, mime, dc,
        {.noSampler = [&] { told++; }, .sampler = &sampler});
    CHECK(told == 1);
    CHECK(m.pads() == filled);
    CHECK(e.inside(a).size() == 2);
    CHECK(e.commands() == n + 1);
    undo_all_and_back(doc, m, n);
  });
}

TEST_CASE("Note rack: the notes in the names of files", "[noterack]")
{
  using Notes = std::vector<std::optional<uint8_t>>;
  const auto none = std::nullopt;
  CHECK(notesInNames({"/a/Piano C4.wav", "Piano F#2.wav", "Eb3_soft.wav", "bass-A-1.wav"})
        == Notes{60, 42, 51, 9});
  CHECK(notesInNames({"36.wav", "38 snare.wav", "hat_42.wav"}) == Notes{36, 38, 42});
  // The first of two, then the other wherever there is room
  CHECK(notesInNames({"C2 a.wav", "C2 b.wav"}) == Notes{36, none});
  CHECK(notesInNames({"kick C2.wav", "38.wav"}) == Notes{36, 38});
  // The numbers of something else
  CHECK(notesInNames({"kick 01.wav", "kick 02.wav"}) == Notes{none, none});
  CHECK(notesInNames({"808 kick.wav", "kick 24bit.wav"}) == Notes{none, none});
  CHECK(notesInNames({"loop 120 bpm.wav", "loop 90bpm.wav"}) == Notes{none, none});
  CHECK(notesInNames({"take 40.wav", "kick.wav"}) == Notes{none, none});
  CHECK(notesInNames({"a 100 1.wav", "b 100 2.wav"}) == Notes{none, none});
  CHECK(notesInNames({"Beat2.wav", "MC50.wav", "abc3.wav", "/C3/kick.wav"})
        == Notes{none, none, none, none});
  CHECK(notesInNames({}).empty());
}

TEST_CASE("Note rack: sounds go to the notes in their names", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    QTemporaryDir dir;
    const auto drop = [&](PadPlace at, const QStringList& names,
                          std::optional<DropFill> fill = DropFill::Replace,
                          bool byName = true) {
      QMimeData mime;
      QList<QUrl> urls;
      for(const auto& name : names)
        urls.push_back(QUrl::fromLocalFile(wav(dir, name)));
      mime.setUrls(urls);
      ScriptSampler sampler;
      dropOnPads(
          m, at, mime, dc,
          {.chooseFill = [=](int) { return fill; },
           .sampler = &sampler,
           .byName = byName});
    };
    const auto files = [&] {
      std::vector<std::pair<int, QString>> res;
      for(const auto& p : m.pads())
        res.emplace_back(p.note, sourceOf(m, p.id)->metadata().getName().section(' ', -1));
      std::ranges::sort(res);
      return res;
    };
    using Files = std::vector<std::pair<int, QString>>;
    Editor e{doc, m};
    const int n = e.commands();

    // Where they are dropped, unless it is asked for
    drop({.note = 40}, {"w D2.wav", "w F2.wav"}, DropFill::Replace, false);
    CHECK(files() == Files{{40, "D2"}, {41, "F2"}});
    doc.commandStack().undo();

    drop({.note = 40}, {"x D2.wav", "x kick.wav", "x F2.wav", "x snare.wav"});
    CHECK(e.commands() == n + 1);
    CHECK(files() == Files{{38, "D2"}, {40, "kick"}, {41, "F2"}, {42, "snare"}});

    // The empty ones only: that whose note is taken goes on with the others
    drop({.note = 38}, {"y D2.wav", "y G2.wav"}, DropFill::EmptyPads);
    CHECK(e.commands() == n + 2);
    CHECK(
        files()
        == Files{{38, "D2"}, {39, "D2"}, {40, "kick"}, {41, "F2"}, {42, "snare"}, {43, "G2"}});

    // Where it is dropped, when it is alone
    drop({.note = 50}, {"z C2.wav"});
    CHECK(files().back() == std::pair{50, QString{"C2"}});
    undo_all_and_back(doc, m, n);
  });
}

TEST_CASE("Note rack: files over pads that have something ask first", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    QTemporaryDir dir;
    QMimeData mime;
    QList<QUrl> urls;
    for(auto name : {"a.wav", "b.wav", "c.wav"})
      urls.push_back(QUrl::fromLocalFile(wav(dir, name)));
    mime.setUrls(urls);
    addPad(m, -1, 41, js_key, bell(0.5), dc);
    addPad(m, -1, 42, dc);
    Editor e{doc, m};
    const int n = e.commands();
    const auto pads = m.pads();
    ScriptSampler sampler;
    int asked = 0;
    const auto notes = [&] {
      std::vector<int> res;
      for(auto& p : m.pads())
        if(!m.isEmpty(p) && m.padName(p).startsWith("sampler "))
          res.push_back(p.note);
      std::ranges::sort(res);
      return res;
    };
    const auto drop = [&](PadPlace at, std::optional<DropFill> answer) {
      dropOnPads(m, at, mime, dc, {.chooseFill = [&, answer](int there) {
        asked++;
        CHECK(there == 1);
        return answer;
      }, .sampler = &sampler});
    };

    drop({.note = 40}, std::nullopt);
    CHECK(asked == 1);
    CHECK(m.pads() == pads);
    CHECK(e.commands() == n);

    drop({.note = 40}, DropFill::Replace);
    CHECK(notes() == std::vector{40, 41, 42});
    CHECK(m.pads().size() == 3);
    CHECK(e.commands() == n + 1);
    doc.commandStack().undo();
    CHECK(m.pads() == pads);

    drop({.note = 40}, DropFill::EmptyPads);
    CHECK(notes() == std::vector{40, 42, 43});
    CHECK(m.pads().size() == 4);
    doc.commandStack().undo();

    // Nothing is in the way, or no place was chosen
    asked = 0;
    drop({.note = 50}, std::nullopt);
    CHECK(notes() == std::vector{50, 51, 52});
    doc.commandStack().undo();
    drop({}, std::nullopt);
    CHECK(notes().size() == 3);
    doc.commandStack().undo();
    // A single one says where it goes
    mime.setUrls({urls.front()});
    drop({.note = 41}, std::nullopt);
    CHECK(asked == 0);
    undo_all_and_back(doc, m, n);
  });
}

TEST_CASE("Note rack editor: the pads that a drag would fill are marked", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addPad(m, -1, 41, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(0);
    e.view->actions.canDrop = [](const QMimeData&) { return true; };
    int count = 3;
    e.view->actions.droppedPads = [&](const QMimeData&) { return std::vector<std::optional<uint8_t>>(count); };
    const auto pictures = [&] {
      std::vector<QImage> res;
      for(int i = 0; i < 16; i++)
      {
        const auto pad = ossia::find_if(m.pads(), [&](auto& p) { return p.note == 36 + i; });
        res.push_back(e.picture(e.view->rect(
            {Part::Pad, 36 + i, pad != m.pads().end() ? pad->id : 0})));
      }
      return res;
    };
    const auto rest = pictures();
    QMimeData mime;
    Qt::KeyboardModifiers keys;
    const auto over = [&](QEvent::Type t, int note) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setModifiers(keys);
      ev.setPos(e.view->rect({Part::Pad, note}).center());
      ev.setScenePos(e.view->mapToScene(ev.pos()));
      ev.setMimeData(&mime);
      e.view->scene()->sendEvent(e.view, &ev);
      std::vector<int> marked;
      const auto now = pictures();
      for(int i = 0; i < 16; i++)
        if(now[i] != rest[i])
          marked.push_back(36 + i);
      return marked;
    };
    CHECK(over(QEvent::GraphicsSceneDragEnter, 40) == std::vector{40, 41, 42});
    CHECK(over(QEvent::GraphicsSceneDragMove, 45) == std::vector{45, 46, 47});
    CHECK(over(QEvent::GraphicsSceneDragMove, 50) == std::vector{50, 51});
    CHECK(over(QEvent::GraphicsSceneDragLeave, 50).empty());
    count = 1;
    CHECK(over(QEvent::GraphicsSceneDragEnter, 40) == std::vector{40});
    CHECK(over(QEvent::GraphicsSceneDragLeave, 40).empty());

    // Those that name a note go there
    e.view->actions.droppedPads = [&](const QMimeData&) {
      return std::vector<std::optional<uint8_t>>{std::nullopt, 48, std::nullopt, 41};
    };
    CHECK(over(QEvent::GraphicsSceneDragEnter, 40) == std::vector{40, 41, 42, 43});
    keys = Qt::ShiftModifier;
    CHECK(over(QEvent::GraphicsSceneDragMove, 40) == std::vector{40, 41, 42, 48});
    CHECK(e.view->dropsByName());
    keys = {};
    CHECK(over(QEvent::GraphicsSceneDragMove, 40) == std::vector{40, 41, 42, 43});
    CHECK(over(QEvent::GraphicsSceneDragLeave, 40).empty());

    // As many as there are in the folder
    QTemporaryDir dir;
    for(auto name : {"1.wav", "2.wav"})
      wav(dir, name);
    QFile{dir.filePath("readme.txt")}.open(QIODevice::WriteOnly);
    mime.setUrls({QUrl::fromLocalFile(dir.path())});
    const bool sampler = dc.app.interfaces<PadSamplerList>().find("1.wav", dc.app);
    CHECK(droppedPads(mime, dc).size() == (sampler ? 2 : 0));
  });
}

TEST_CASE("Note rack: a movie goes in one pad with its sound", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    QTemporaryDir dir;
    const auto one = score::test::movieWithSound(dir.path(), "one.mov");
    const auto two = score::test::movieWithSound(dir.path(), "two.mov");
    if(one.isEmpty() || two.isEmpty())
      SKIP("no ffmpeg");
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(one), QUrl::fromLocalFile(two)});
    const auto a = addPad(m, -1, 40, js_key, bell(0.5), dc);
    Editor e{doc, m};
    const int n = e.commands();

    class MovieSampler final : public PadSampler
    {
      SCORE_CONCRETE("94c0b6cf-5a1b-4d1b-a4b7-6e6f1f1c2b77")
    public:
      bool isThere(const score::ApplicationContext&) const override { return true; }
      bool takes(const QString&) const override { return true; }
      Process::ProcessModel* make(
          Scenario::Command::Macro& m, const Process::ProcessModel& graph, const QString&,
          QPointF pos, const score::DocumentContext&) const override
      {
        return m.createChildProcess(graph, js_key, bell(0.5), pos);
      }
      bool made(const Process::ProcessModel&) const override { return false; }
      void load(
          Scenario::Command::Macro&, const Process::ProcessModel&, const QString&,
          const score::DocumentContext&) const override
      {
      }
      Process::ControlInlet* rootNote(const Process::ProcessModel&) const override
      {
        return nullptr;
      }
    } sampler;

    const auto given = [&](int32_t id) {
      std::vector<PortType> res;
      auto& graph = static_cast<const Nodal::Model&>(*m.graph(*m.pad(id)));
      const auto ports = graph.portsNode(false);
      REQUIRE(ports);
      for(auto in : ports->inlets())
        if(!in->cables().empty())
          res.push_back(in->type());
      return res;
    };
    const auto has = [&](int32_t id) {
      const auto types = given(id);
      return ossia::contains(types, PortType::Audio)
             && ossia::contains(types, PortType::Texture);
    };

    SECTION("On free notes")
    {
      dropOnPads(m, {.note = 50}, mime, dc, {.sampler = &sampler});
      CHECK(e.commands() == n + 1);
      REQUIRE(m.pads().size() == 3);
      CHECK(m.pads()[1].note == 50);
      CHECK(m.pads()[2].note == 51);
      for(int i : {1, 2})
      {
        CHECK(e.inside(m.pads()[i].id).size() == 2);
        CHECK(!m.pads()[i].sends);
        CHECK(has(m.pads()[i].id));
      }
    }
    SECTION("On a pad that has a sound")
    {
      dropOnPads(m, {.pad = a}, mime, dc, {.sampler = &sampler});
      REQUIRE(m.pads().size() == 2);
      CHECK(e.inside(a).size() == 2);
      CHECK(has(a));
      CHECK(m.pads()[1].note == 41);
    }
    SECTION("Without a sampler its pictures stay")
    {
      if(dc.app.interfaces<PadSamplerList>().find(one, dc.app))
        return;
      int told = 0;
      dropOnPads(m, {.note = 50}, mime, dc, {.noSampler = [&] { told++; }});
      CHECK(told == 1);
      REQUIRE(m.pads().size() == 3);
      CHECK(given(m.pads()[1].id) == std::vector{PortType::Texture});
    }
    undo_all_and_back(doc, m, n);
  });
}

TEST_CASE("Note rack editor: only the plus of an empty place adds", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    Editor e{doc, m};
    int asked = 0;
    e.view->actions.newPad = [&](std::optional<uint8_t>) { asked++; };
    const auto click = [&](QPointF from, QPointF to) {
      e.mouse(QEvent::GraphicsSceneMousePress, from);
      e.mouse(QEvent::GraphicsSceneMouseRelease, to);
      settle();
      return std::exchange(asked, 0);
    };
    for(const View::Hit place : {View::Hit{Part::Pad, 41}, View::Hit{Part::Nodes}})
    {
      const auto r = e.view->rect(place);
      REQUIRE(r.width() > 60.);
      REQUIRE(r.height() > 40.);
      const auto sign = r.center(), beside = sign + QPointF{20., 0.};
      REQUIRE(e.view->hit(beside) == place);
      CHECK(click(beside, beside) == 0);
      CHECK(click(beside, sign) == 0);
      CHECK(click(sign, beside) == 0);
      CHECK(e.view->selectedPlace() == 41);
      CHECK(click(sign, sign) == 1);
    }
  });
}

TEST_CASE("Note rack editor: a picked process goes on a pad", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    Editor e{doc, m};
    std::optional<std::optional<uint8_t>> asked;
    int32_t to{};
    e.view->actions.newPad = [&](std::optional<uint8_t> n) { asked = n; };
    e.view->actions.addTo = [&](int32_t id) { to = id; };

    e.click({Part::Pad, 41});
    REQUIRE(asked);
    CHECK(*asked == 41);
    asked.reset();
    CHECK(e.view->addProcessAt(e.view->mapToScene(e.note(43))));
    REQUIRE(asked);
    CHECK(*asked == 43);

    Library::PickedProcess p;
    p.key = js_key;
    p.customData = bell(0.5);
    e.presenter->addPicked(43, p);
    settle();
    REQUIRE(m.pads().size() == 1);
    CHECK(m.pads()[0].note == 43);
    CHECK(e.view->selectedPad() == m.pads()[0].id);
    CHECK(e.presenter->graphPresenter());
    e.presenter->addPicked(std::nullopt, p);
    REQUIRE(m.pads().size() == 2);
    CHECK(m.pads()[1].note == 36);

    CHECK(e.view->addProcessAt(e.view->mapToScene(e.pad(m.pads()[0].id))));
    CHECK(to == m.pads()[0].id);
    p.customData = half;
    e.presenter->addPickedTo(to, p);
    CHECK(e.inside(to).size() == 2);

    // A pad that was saved is a pad here, on the note that was asked for
    Library::PickedProcess saved;
    saved.key = Metadata<ConcreteKey_k, Model>::get();
    const auto preset = Process::Preset::fromJson(
        doc.context().app.interfaces<Process::ProcessFactoryList>(),
        e.presenter->padPreset(to)->data(score::mime::processpreset()));
    REQUIRE(preset);
    saved.preset = *preset;
    e.presenter->addPicked(38, saved);
    settle();
    REQUIRE(m.pads().size() == 3);
    const auto added = m.pads()[2].id;
    CHECK(m.pads()[2].note == 38);
    CHECK(e.inside(added).size() == 2);
    CHECK(ossia::none_of(e.inside(added), [](const auto* in) {
      return qobject_cast<const Model*>(in);
    }));
    const auto other = m.pads()[1].id;
    REQUIRE(e.inside(other).size() == 1);
    const int n = e.commands();
    e.presenter->addPickedTo(other, saved);
    settle();
    CHECK(e.commands() == n + 1);
    CHECK(m.pads().size() == 3);
    CHECK(m.pad(other)->note == 36);
    CHECK(e.inside(other).size() == 2);

    // The graph under them takes its own
    CHECK(!e.view->addProcessAt(
        e.view->mapToScene(e.view->nodesRect().topLeft() + QPointF{100., 40.})));
  });
}

TEST_CASE("Note rack editor: a drag over the banks", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    Editor e{doc, m};
    QMimeData mime;
    js(mime, bell(0.5));
    const auto over = [&](QEvent::Type t, QPointF pos) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(e.view->mapToScene(pos));
      ev.setMimeData(&mime);
      e.view->scene()->sendEvent(e.view, &ev);
    };
    // Only on its way to the pads
    over(QEvent::GraphicsSceneDragEnter, e.at({Part::Bank, 5}));
    over(QEvent::GraphicsSceneDragMove, e.at({Part::Bank, 4}));
    over(QEvent::GraphicsSceneDragMove, e.note(40));
    score::test::run_events_for(700);
    CHECK(e.view->bank() == 2);
    // Held there
    over(QEvent::GraphicsSceneDragMove, e.at({Part::Bank, 4}));
    CHECK(e.view->bank() == 2);
    CHECK(score::test::wait_until([&] { return e.view->bank() == 4; }, 3000));
    over(QEvent::GraphicsSceneDragMove, e.note(noteOf(4, 1)));
    over(QEvent::GraphicsSceneDrop, e.note(noteOf(4, 1)));
    settle();
    REQUIRE(m.pads().size() == 1);
    CHECK(m.pads()[0].note == noteOf(4, 1));
  });
}

TEST_CASE("Note rack: one pad has a sound and something else", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    Editor e{doc, m};
    const int start = doc.commandStack().currentIndex();
    QMimeData sound, notes;
    js(sound, bell(0.5));
    js(notes, echo);
    REQUIRE(e.drop(e.note(40), sound));
    const auto a = m.pads()[0].id;
    const auto first = *m.pad(a)->source;
    const auto cabled = [&](const Process::ProcessModel& p, PortType type) {
      const auto outputs = e.graph(a).portsNode(false);
      CHECK(after(p, type, doc) == std::pair<const QObject*, int>{outputs, 1});
      CHECK(padPorts(p).notes->cables().size() == 1);
    };
    const auto other = [&](const auto& id) -> const Process::ProcessModel* {
      const auto all = e.inside(a);
      REQUIRE(all.size() == 2);
      REQUIRE(ossia::any_of(all, [&](auto p) { return p->id() == id; }));
      return all[0]->id() == id ? all[1] : all[0];
    };

    // It makes nothing of what the sound does: both stay
    int n = e.commands();
    REQUIRE(e.drop(e.pad(a), notes));
    CHECK(e.commands() == n + 1);
    CHECK(m.pads().size() == 1);
    CHECK(m.pad(a)->source == first);
    cabled(*other(first), PortType::Midi);
    cabled(e.graph(a).nodes.at(first), PortType::Audio);

    // Each one gives way to what makes the same
    auto second = other(first)->id();
    REQUIRE(e.drop(e.pad(a), notes));
    CHECK(e.commands() == n + 2);
    CHECK(m.pad(a)->source == first);
    CHECK(other(first)->id() != second);
    cabled(*other(first), PortType::Midi);
    second = other(first)->id();
    REQUIRE(e.drop(e.pad(a), sound));
    CHECK(e.commands() == n + 3);
    CHECK(m.pad(a)->source == other(second)->id());
    CHECK(m.pad(a)->source != first);
    cabled(*other(second), PortType::Audio);

    // The picker, a preset, a sound, and what comes from elsewhere
    auto source = *m.pad(a)->source;
    Library::PickedProcess picked;
    picked.key = js_key;
    picked.customData = echo;
    e.presenter->addPickedTo(a, picked);
    CHECK(m.pad(a)->source == source);
    CHECK(other(source)->id() != second);
    second = other(source)->id();

    QMimeData preset;
    preset.setData(
        score::mime::processpreset(), other(source)->savePreset().toJson());
    REQUIRE(e.drop(e.pad(a), preset));
    CHECK(m.pad(a)->source == source);
    CHECK(other(source)->id() != second);
    second = other(source)->id();

    QTemporaryDir dir;
    QMimeData file;
    file.setUrls({QUrl::fromLocalFile(wav(dir, "kick.wav"))});
    ScriptSampler sampler;
    dropOnPads(m, {.pad = a}, file, dc, {.sampler = &sampler});
    CHECK(m.pad(a)->source == other(second)->id());
    CHECK(m.pad(a)->source != source);
    source = *m.pad(a)->source;

    auto elsewhere = score::test::add_process(
        doc, QString::fromUtf8(score::uuids::toByteArray(js_key.impl())), echo);
    REQUIRE(elsewhere);
    QMimeData moving;
    {
      JSONReader json;
      json.stream.StartObject();
      Process::copyProcess(json, *elsewhere);
      json.obj["Path"] = score::IDocument::path(*elsewhere);
      json.obj["Duration"] = elsewhere->duration().msec();
      json.stream.EndObject();
      moving.setData(score::mime::layerdata(), json.toByteArray());
    }
    n = e.commands();
    REQUIRE(e.drop(e.pad(a), moving));
    CHECK(e.commands() == n + 1);
    CHECK(m.pad(a)->source == source);
    CHECK(other(source)->id() != second);
    cabled(*other(source), PortType::Midi);

    undo_all_and_back(doc, m, start);
  });
}

static bool isShown(const QGraphicsScene& scene, const Process::Port& port)
{
  return ossia::any_of(scene.items(), [&](QGraphicsItem* item) {
    const auto p = dynamic_cast<Dataflow::PortItem*>(item);
    return p && &p->port() == &port && p->isVisible();
  });
}

TEST_CASE("Note rack: the graph of a pad shows what it uses", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.click({Part::Pad, 36, a});
    score::test::run_events_for(100);
    auto& graph = e.graph(a);
    auto& scene = *e.view->scene();
    CHECK(isShown(scene, *graph.portsNode(true)->outlets().front()));
    CHECK_FALSE(isShown(scene, *graph.inlet));
    CHECK_FALSE(isShown(scene, *graph.outlet));

    // One of its own has them
    auto alone = qobject_cast<Nodal::Model*>(score::test::add_process(
        doc,
        QString::fromUtf8(
            score::uuids::toByteArray(
                Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
        {}));
    REQUIRE(alone);
    CHECK(alone->usesOwnPorts());
    auto p = score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(doc);
    p->setDisplayedProcess(alone);
    score::test::run_events_for(200);
    CHECK(isShown(p->view().scene(), *alone->inlet));
    CHECK(isShown(p->view().scene(), *alone->outlet));
  });
}

TEST_CASE("Note rack: an event is added to the inputs of a pad", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.click({Part::Pad, 36, a});
    score::test::run_events_for(100);
    auto& graph = e.graph(a);

    const auto offered = [&](const Nodal::PortsModel& node) {
      QMenu menu;
      Nodal::fillAddPortMenu(menu, node, dc);
      QStringList res;
      for(auto act : menu.actions())
        if(!act->isSeparator())
          res << act->text();
      return res;
    };
    const QStringList types{"Audio", "MIDI", "Value", "Texture", "Geometry"};
    const auto choose = [&](const QString& name) {
      QMenu menu;
      Nodal::fillAddPortMenu(menu, *graph.portsNode(true), dc);
      for(auto act : menu.actions())
        if(act->text() == name)
          act->trigger();
      settle();
    };
    // The notes of the pad only go to the MIDI input there is
    const QStringList inputs{"Audio", "Value", "Texture", "Geometry"};
    CHECK(
        offered(*graph.portsNode(true))
        == QStringList{"Note pressure", "Note bend", "Note slide"} + inputs);
    CHECK(offered(*graph.portsNode(false)) == types);

    const int n = e.commands();
    choose("Note bend");
    CHECK(e.commands() == n + 1);
    const auto kind = int(ossia::rack_event::bend);
    REQUIRE(eventPorts(graph)[kind]);
    const auto inner = graph.innerPort(*eventPorts(graph)[kind]);
    REQUIRE(inner);
    CHECK(inner->name() == "Note bend");
    CHECK(inner->description().contains("-1"));
    CHECK(
        offered(*graph.portsNode(true))
        == QStringList{"Note pressure", "Note slide"} + inputs);
    doc.commandStack().undo();
    settle();
    CHECK_FALSE(eventPorts(graph)[kind]);
    CHECK(graph.portsNode(true)->outlets().size() == 5);
    doc.commandStack().redo();
    settle();
    CHECK(eventPorts(graph)[kind]);

    // One that was removed is offered again
    CommandDispatcher<>{dc.commandStack}.submit(
        graph.userPortList().makeRemove(*eventPorts(graph)[0]));
    settle();
    CHECK(offered(*graph.portsNode(true)).front() == "Note on");
    CommandDispatcher<>{dc.commandStack}.submit(
        graph.userPortList().makeRemove(*padPorts(graph).notes));
    settle();
    CHECK(offered(*graph.portsNode(true)).contains("MIDI"));

    // The button is on the nodes of the graph
    int buttons = 0;
    for(auto item : e.view->scene()->items())
      if(item->type() == Dataflow::CableDropItem::Type && item->isVisible())
        buttons++;
    CHECK(buttons == 2);
  });
}

TEST_CASE("Note rack: a cable dropped on the + of a pad gets a port", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.click({Part::Pad, 36, a});
    score::test::run_events_for(100);
    auto& graph = e.graph(a);
    const auto sources = sourcesOf(m, *m.pad(a), dc);
    REQUIRE(sources.size() == 1);
    auto& source = *sources.front();

    const auto portItem = [&](const Process::Port& p) -> Dataflow::PortItem* {
      for(auto item : e.view->scene()->items())
        if(auto pi = qgraphicsitem_cast<Dataflow::PortItem*>(item); pi && &pi->port() == &p)
          return pi;
      return nullptr;
    };
    //! The buttons that take a cable from this port
    const auto drop = [&](const Process::Port& from) {
      const bool to_inlet = qobject_cast<const Process::Outlet*>(&from);
      Dataflow::PortItem::clickedPort = portItem(from);
      REQUIRE(Dataflow::PortItem::clickedPort);
      std::vector<Dataflow::CableDropItem*> takes;
      for(auto item : e.view->scene()->items())
        if(item->type() == Dataflow::CableDropItem::Type)
          if(auto d = static_cast<Dataflow::CableDropItem*>(item);
             d->acceptsCable(from.type(), to_inlet))
            takes.push_back(d);
      REQUIRE(takes.size() == 1);
      takes.front()->dropCable(from, {});
      Dataflow::PortItem::clickedPort = nullptr;
      settle();
    };
    const auto check = [&](const Process::Port& from, bool inputs) {
      const auto count = [&] {
        const auto node = graph.portsNode(inputs);
        return inputs ? node->outlets().size() : node->inlets().size();
      };
      const auto ports = count();
      const auto cables = from.cables().size();
      const int n = e.commands();
      drop(from);
      CHECK(e.commands() == n + 1);
      REQUIRE(count() == ports + 1);
      REQUIRE(from.cables().size() == cables + 1);
      const auto node = graph.portsNode(inputs);
      const Process::Port* made{};
      if(inputs)
        made = node->outlets().back();
      else
        made = node->inlets().back();
      CHECK(made->type() == from.type());
      CHECK(made->cables().size() == 1);
      doc.commandStack().undo();
      settle();
      CHECK(count() == ports);
      CHECK(from.cables().size() == cables);
      doc.commandStack().redo();
      settle();
      CHECK(count() == ports + 1);
      CHECK(from.cables().size() == cables + 1);
    };
    REQUIRE(!source.outlets().empty());
    REQUIRE(!source.inlets().empty());
    check(*source.outlets().front(), false);
    // It would get no notes
    const auto& notes = *source.inlets().front();
    REQUIRE(notes.type() == PortType::Midi);
    Dataflow::PortItem::clickedPort = portItem(notes);
    for(auto item : e.view->scene()->items())
      if(item->type() == Dataflow::CableDropItem::Type)
        CHECK_FALSE(static_cast<Dataflow::CableDropItem*>(item)->acceptsCable(
            PortType::Midi, false));
    Dataflow::PortItem::clickedPort = nullptr;
    // One that another score has stays
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::AddUserPort{
        graph, true, PortType::Midi, "MIDI In", graph.userPortList().newId()});
    REQUIRE(graph.portsNode(true)->outlets().size() == 6);
    const auto copy = score::test::reload_via_json(dc.app, doc);
    REQUIRE(copy);
    auto rack = copy->model().findChild<Model*>();
    REQUIRE(rack);
    const auto loaded = qobject_cast<Nodal::Model*>(rack->graph(*rack->pad(a)));
    REQUIRE(loaded);
    CHECK(loaded->portsNode(true)->outlets().size() == 6);
  });
}

TEST_CASE("Note rack editor: the edit actions are for its pads", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& other = make_rack(doc);
    const auto a = addPad(m, -1, 36, dc), b = addPad(m, -1, 38, dc);
    Editor e{doc, m};
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        doc);
    if(!score::test::showAndActivate(*p->view().view().window()))
      SKIP("the window cannot be activated here");
    const auto act = [&]<typename A>(std::type_identity<A>) {
      p->view().view().setFocus();
      dc.app.actions.action<A>().action()->trigger();
      settle();
    };
    const auto del = std::type_identity<Actions::RemoveElements>{};
    const auto processes = [&] {
      return qobject_cast<Scenario::IntervalModel*>(m.parent())->processes.size();
    };
    REQUIRE(processes() == 3);

    dc.selectionStack.pushNewSelection({&other});
    settle();
    e.click({Part::Pad, 36, a});
    act(std::type_identity<Actions::CopyContent>{});
    act(del);
    CHECK(processes() == 3);
    CHECK(!m.pad(a));
    CHECK(m.pad(b));
    // A key held down
    act(del);
    CHECK(m.pads().size() == 1);
    CHECK(processes() == 3);
    act(std::type_identity<Actions::PasteElements>{});
    CHECK(m.pads().size() == 2);
    act(std::type_identity<Actions::CutContent>{});
    CHECK(m.pads().size() == 1);
    CHECK(m.pad(b));

    // Not in the middle of a gesture, that Escape cancels
    e.click({Part::Pad, 38, b});
    const int n = e.commands();
    const auto note = e.at({Part::Note});
    e.mouse(QEvent::GraphicsSceneMousePress, note);
    e.mouse(QEvent::GraphicsSceneMouseMove, note - QPointF{0., 120.});
    CHECK(m.pad(b)->note == 58);
    CHECK(e.view->bank() == 3);
    act(del);
    REQUIRE(m.pad(b));
    CHECK(e.presenter->deselectAll());
    CHECK(m.pad(b)->note == 38);
    CHECK(e.view->bank() == 2);
    e.mouse(QEvent::GraphicsSceneMouseRelease, note - QPointF{0., 120.});
    CHECK(m.pad(b)->note == 38);
    CHECK(e.commands() == n);

    e.mouse(QEvent::GraphicsSceneMousePress, e.pad(b));
    e.mouse(QEvent::GraphicsSceneMouseMove, e.note(40));
    CHECK(e.presenter->deselectAll());
    e.mouse(QEvent::GraphicsSceneMouseRelease, e.note(40));
    CHECK(m.pad(b)->note == 38);
    CHECK(e.commands() == n);
    CHECK(e.view->message().isEmpty());

    // The name, in place
    const auto type = [&](const QString& text) {
      QKeyEvent f2{QEvent::KeyPress, Qt::Key_F2, Qt::NoModifier};
      e.view->scene()->sendEvent(e.view, &f2);
      CHECK(f2.isAccepted());
      const auto editor = e.view->editor();
      REQUIRE(editor);
      editor->line().setText(text);
      QKeyEvent ev{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
      e.view->scene()->sendEvent(editor, &ev);
      settle();
    };
    type(m.padName(*m.pad(b)));
    CHECK(e.commands() == n);
    type("Snare");
    CHECK(m.pad(b)->name == "Snare");
    CHECK(e.commands() == n + 1);

    e.view->clearFocus();
    CHECK_FALSE(e.presenter->remove());
    CHECK_FALSE(e.presenter->copy());
  });
}

TEST_CASE("Note rack editor: Escape cancels, then goes back", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.click({Part::Pad, 36, a});
    settle();
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        doc);
    const auto canvas = dynamic_cast<Dataflow::HostPresenter*>(e.presenter->graphPresenter());
    REQUIRE(canvas);
    CHECK(ossia::any_of(canvas->canvasItem().childItems(), [](auto item) {
      return dynamic_cast<score::ZoomItem*>(item);
    }));
    const auto escape = [&] {
      QKeyEvent ev{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
      QApplication::sendEvent(&p->view().view(), &ev);
      settle();
    };
    e.mouse(QEvent::GraphicsSceneMousePress, e.pad(a));
    e.mouse(QEvent::GraphicsSceneMouseMove, e.note(40));
    REQUIRE(e.view->inGesture());
    escape();
    REQUIRE(p->displayedProcess() == &m);
    CHECK(!e.view->inGesture());
    e.mouse(QEvent::GraphicsSceneMouseRelease, e.note(40));
    CHECK(m.pad(a)->note == 36);

    dc.selectionStack.pushNewSelection({&m});
    escape();
    CHECK(p->displayedProcess() == nullptr);
  });
}

TEST_CASE("The outputs of a graph are right of a node that was never shown", "[nodal][gui]")
{
  in_editor([](score::Document& doc, Model&) {
    auto& dc = doc.context();
    const auto graph = dynamic_cast<Nodal::Model*>(score::test::add_process(
        doc, score::uuids::toByteArray(Metadata<ConcreteKey_k, Nodal::Model>::get().impl()),
        {}));
    REQUIRE(graph);
    QString controls = "Script {\n";
    for(int i = 0; i < 6; i++)
      controls += QStringLiteral(
                      "  FloatSlider { objectName: \"A long name %1\"; min: 0; max: 1; "
                      "init: 0 }\n")
                      .arg(i);
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, dc};
    const auto node = m.createChildProcess(
        *graph, js_key, bell(0.5).replace("Script {", controls), QPointF{40., 40.});
    REQUIRE(node);
    m.commit();
    const double end = 40. + Scenario::nodeRect(*node, dc).right();
    REQUIRE(end > 40. + 200.);
    // As it is made, and as a child of a host is
    for(const QSizeF size : {QSizeF{200., 100.}, QSizeF{100., 100.}})
    {
      node->setSize(size);
      CHECK(Nodal::PortsBlock::place(graph->nodes, false, dc).x() == end + 50.);
      CHECK(Nodal::PortsBlock::place(graph->nodes, true, dc).x() < 40. - 100.);
    }
    // Shown, its size is known
    node->setSize({300., 120.});
    CHECK(Nodal::PortsBlock::place(graph->nodes, false, dc).x() == 390.);
  });
}

TEST_CASE("Note rack: what leaves a chain of two types for a pad closes both", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto both = QStringLiteral(R"_(import Score
Script {
  AudioInlet { id: in1 }
  MidiInlet { id: in2 }
  AudioOutlet { id: out1 }
  MidiOutlet { id: out2 }
  tick: function(token, state) { }
})_");
    auto& seq = *qobject_cast<EffectSequencer::Model*>(score::test::add_process(
        doc,
        QString::fromUtf8(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, EffectSequencer::Model>::get().impl())),
        {}));
    EffectSequencer::addLane(seq, -1, EffectSequencer::laneGraphKey(), {}, dc);
    auto& graph = safe_cast<Nodal::Model&>(*seq.graph(seq.lanes()[0]));
    for(int i = 0; i < 3; i++)
      EffectSequencer::insertEffect(graph, js_key, both, dc);

    const auto next = [&](const Process::ProcessModel& p) {
      std::vector<const QObject*> res;
      for(auto o : p.outlets())
        for(auto& c : o->cables())
          res.push_back(c.find(dc).sink().find(dc).parent());
      return res;
    };
    // The one in the middle
    const Process::ProcessModel* middle{};
    for(auto& p : graph.nodes)
      if(!graph.ownsChild(p) && next(p).size() == 2
         && !graph.ownsChild(*qobject_cast<const Process::ProcessModel*>(next(p)[0]))
         && !ossia::contains(next(*graph.portsNode(true)), &p))
        middle = &p;
    REQUIRE(middle);
    const auto last = next(*middle)[0];
    const Process::ProcessModel* first{};
    for(auto& p : graph.nodes)
      if(ossia::contains(next(p), middle))
        first = &p;
    REQUIRE(first);
    const auto to = [&](const QObject* p) {
      return std::ranges::count(next(*first), p);
    };
    REQUIRE(to(middle) == 2);
    REQUIRE(to(last) == 0);

    QMimeData mime;
    JSONReader r;
    r.stream.StartObject();
    Process::copyProcess(r, *middle);
    r.obj["Path"] = score::IDocument::path(*middle);
    r.obj["Duration"] = 1000.;
    r.obj["View"] = QStringLiteral("Nodal");
    r.stream.EndObject();
    mime.setData(score::mime::layerdata(), r.toByteArray());
    dropOnPads(m, {.note = 40}, mime, dc, {});
    settle();
    REQUIRE(m.pads().size() == 1);
    CHECK(to(last) == 2);
    doc.commandStack().undo();
  });
}

TEST_CASE("Note rack: another sound in the sampler of a pad", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    QTemporaryDir dir;
    const auto drop = [&](int32_t pad, const PadSampler& sampler, QStringList names) {
      QMimeData mime;
      QList<QUrl> urls;
      for(const auto& name : names)
        urls.push_back(QUrl::fromLocalFile(wav(dir, name)));
      mime.setUrls(urls);
      dropOnPads(m, {.pad = pad, .note = 36}, mime, dc, {.sampler = &sampler});
      settle();
    };
    ScriptSampler sampler;
    drop(0, sampler, {"kick.wav"});
    REQUIRE(m.pads().size() == 1);
    const auto a = m.pads()[0].id;
    auto p = *m.pad(a);
    p.sends = 50;
    p.volume = 0.5f;
    setPad(m, p, dc);
    const auto source = sourceOf(m, a);
    CommandDispatcher<> disp{dc.commandStack};
    disp.submit<Process::SetLoop>(*source, true);
    const auto links = cables(doc).size();
    const int n = stack.currentIndex();
    p = *m.pad(a);

    drop(a, sampler, {"clap.wav", "hat.wav"});
    CHECK(stack.currentIndex() == n + 1);
    REQUIRE(m.pads().size() == 2);
    CHECK(sourceOf(m, a) == source);
    CHECK(source->loops());
    CHECK(*m.pad(a) == p);
    CHECK(m.padName(*m.pad(a)) == "sampler clap");
    CHECK(m.padName(m.pads()[1]) == "sampler hat");
    CHECK(cables(doc).size() > links);
    stack.undo();
    settle();
    CHECK(m.padName(*m.pad(a)) == "sampler kick");
    CHECK(cables(doc).size() == links);

    // Found again when the pad does not say which one makes its sound
    REQUIRE(insertInPad(m, a, js_key, half, dc));
    p = *m.pad(a);
    p.source = {};
    setPad(m, p, dc);
    drop(a, sampler, {"clap.wav"});
    CHECK(m.padName(*m.pad(a)) == "sampler clap");
    CHECK(*m.pad(a) == p);
    CHECK(source->loops());
  });
}

TEST_CASE("Note rack: each sound has the note of its pad, and its own pitch", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    auto registered = std::make_unique<ScriptSampler>();
    registered->pitched = true;
    const auto& sampler = *registered;
    const_cast<PadSamplerList&>(dc.app.interfaces<PadSamplerList>())
        .insert(std::move(registered));
    QTemporaryDir dir;
    QMimeData mime;
    QList<QUrl> urls;
    for(const auto name : {"a.wav", "b.wav", "c.wav"})
      urls.push_back(QUrl::fromLocalFile(wav(dir, name)));
    mime.setUrls(urls);
    dropOnPads(m, {.note = 40}, mime, dc, {.sampler = &sampler});
    settle();
    REQUIRE(m.pads().size() == 3);
    const auto root = [&](int32_t pad) {
      const auto in = sampler.rootNote(*sourceOf(m, pad));
      REQUIRE(in);
      return ossia::convert<int>(in->value());
    };
    const auto follows = [&] {
      return ossia::all_of(m.pads(), [&](const Pad& p) {
        return !p.sends && p.sentNote() == p.note && root(p.id) == p.note;
      });
    };
    CHECK(follows());
    CHECK(m.pads()[0].note == 40);
    CHECK(m.pads()[1].note == 41);
    CHECK(m.pads()[2].note == 42);
    const auto a = m.pads()[0].id, b = m.pads()[1].id;

    // Another note, by any way
    Editor e{doc, m};
    e.click({Part::Pad, 40, a});
    const auto at = e.at({Part::Note});
    e.drag({at, at + QPointF{0., 12.}, at + QPointF{0., 24.}});
    CHECK(m.pad(a)->note == 36);
    CHECK(follows());
    stack.undo();
    CHECK(m.pad(a)->note == 40);
    CHECK(follows());
    stack.redo();
    CHECK(follows());
    swapNotes(m, a, b, dc);
    CHECK(m.pad(a)->note == 41);
    CHECK(follows());
    {
      const auto made = pastePads(m, -1, copyPads(m, {a}, dc), dc);
      REQUIRE(made.size() == 1);
      CHECK(m.pad(made[0])->note != m.pad(a)->note);
      CHECK(follows());
    }

    // A root note of its own stays, also when the pad goes to that very note
    {
      const auto in = sampler.rootNote(*sourceOf(m, b));
      const int note = m.pad(b)->note;
      in->setValue(60);
      auto moved = *m.pad(b);
      moved.note = 60;
      setPad(m, moved, dc);
      CHECK(root(b) == 60);
      stack.undo();
      CHECK(m.pad(b)->note == note);
      CHECK(root(b) == 60);
      stack.redo();
      CHECK(root(b) == 60);
      stack.undo();
      CHECK(root(b) == 60);
      in->setValue(note);
    }

    // One that sends another note is played at that pitch, wherever it goes
    auto p = *m.pad(a);
    p.sends = 50;
    setPad(m, p, dc);
    CHECK(root(a) == 41);
    p.note = 70;
    setPad(m, p, dc);
    CHECK(root(a) == 41);
    CHECK(m.pad(a)->sentNote() == 50);
  });
}

TEST_CASE("Note rack: its node has the same size after a redo", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    Process::DataflowManager dfm;
    FocusDispatcher focus;
    const Process::Context pctx{doc.context(), dfm, focus};
    QGraphicsScene scene;
    auto root = new QGraphicsRectItem{QRectF{0., 0., 2000., 2000.}};
    scene.addItem(root);
    auto node = new Process::NodeItem{m, pctx, TimeVal::fromMsecs(1000.), root};
    settle();
    QGraphicsItem* corner{};
    for(auto child : node->childItems())
      if(child->zValue() >= 1000. && child->boundingRect() == QRectF{-10., -10., 10., 10.})
        corner = child;
    REQUIRE(corner);
    const auto before = m.size();
    const QPointF from = corner->mapToScene(QPointF{-4., -4.}), to = from + QPointF{700., 90.};
    const auto mouse = [&](QEvent::Type t, QPointF at, Qt::MouseButtons buttons) {
      QGraphicsSceneMouseEvent ev{t};
      ev.setScenePos(at);
      ev.setButtonDownScenePos(Qt::LeftButton, from);
      ev.setButton(t == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : Qt::LeftButton);
      ev.setButtons(buttons);
      QApplication::sendEvent(&scene, &ev);
    };
    mouse(QEvent::GraphicsSceneMousePress, from, Qt::LeftButton);
    mouse(QEvent::GraphicsSceneMouseMove, from + QPointF{300., 40.}, Qt::LeftButton);
    mouse(QEvent::GraphicsSceneMouseMove, to, Qt::LeftButton);
    mouse(QEvent::GraphicsSceneMouseRelease, to, Qt::NoButton);
    const auto after = m.size();
    CHECK(after.width() == 640.);
    CHECK(after.height() == before.height() + 90.);
    doc.commandStack().undo();
    CHECK(m.size() == before);
    doc.commandStack().redo();
    CHECK(m.size() == after);
    doc.commandStack().undo();
    CHECK(m.size() == before);
    delete root;
  });
}

TEST_CASE("Note rack editor: a pad that was moved is cut and pasted where it is", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    const auto id = addPad(m, -1, 36, js_key, bell(0.5), doc.context());
    Editor e{doc, m};
    e.click({Part::Pad, 36, id});
    e.drag({e.pad(id), e.note(42), e.note(44)});
    REQUIRE(m.pad(id)->note == 44);
    CHECK(e.view->selectedPad() == id);
    REQUIRE(e.presenter->cut());
    CHECK(m.pads().empty());
    CHECK(e.view->selectedPlace() == uint8_t(44));
    REQUIRE(e.presenter->paste());
    REQUIRE(m.pads().size() == 1);
    CHECK(m.pads()[0].note == 44);
  });
}

TEST_CASE("Note rack editor: a pad is pasted after the one that is chosen", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, dc);
    addPad(m, -1, 44, dc);
    auto p = *m.pad(a);
    p.name = "Kick";
    setPad(m, p, dc);
    Editor e{doc, m};
    const auto noteOf = [&](std::size_t i) { return int(m.pads().at(i).note); };
    e.click({Part::Pad, 36, a});
    REQUIRE(e.presenter->copy());
    e.click({Part::Pad, 44, m.pads()[1].id});
    REQUIRE(e.presenter->paste());
    REQUIRE(m.pads().size() == 3);
    CHECK(noteOf(2) == 45);
    CHECK(m.pads()[2].name == "Kick");
    doc.commandStack().undo();
    CHECK(m.pads().size() == 2);

    // Taken and put back
    e.click({Part::Pad, 36, a});
    REQUIRE(e.presenter->cut());
    REQUIRE(e.presenter->paste());
    CHECK(noteOf(1) == 36);
    CHECK(m.pads()[1].name == "Kick");
  });
}

TEST_CASE("Note rack: folders, and what is not for a pad", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    Editor e{doc, m};
    QTemporaryDir dir;
    QDir{dir.path()}.mkdir("kit");
    QDir{dir.path()}.mkdir("empty");
    wav(dir, "kit/02 snare.wav");
    wav(dir, "kit/01 kick.wav");
    const auto text = [&](const QString& name) {
      QFile f{dir.filePath(name)};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("some words");
    };
    text("kit/readme.txt");
    text("notes.md");
    text("broken.wav");
    const auto files = [&](const char* name) {
      auto mime = std::make_unique<QMimeData>();
      mime->setUrls({QUrl::fromLocalFile(dir.filePath(name))});
      return mime;
    };

    const int n = e.commands();
    CHECK(!e.drop(e.note(40), *files("empty")));
    for(auto name : {"notes.md", "broken.wav"})
    {
      e.view->setMessage({});
      REQUIRE(e.drop(e.note(40), *files(name)));
      CHECK(e.view->message() == "Nothing here can go on a pad");
    }
    CHECK(m.pads().empty());
    CHECK(e.commands() == n);

    CHECK(canDropOnPads(m, *files("kit"), dc));
    ScriptSampler sampler;
    dropOnPads(m, {.note = 40}, *files("kit"), dc, {.sampler = &sampler});
    REQUIRE(m.pads().size() == 2);
    CHECK(e.commands() == n + 1);
    CHECK(m.pads()[0].note == 40);
    CHECK(m.padName(m.pads()[0]) == "sampler 01 kick");
    CHECK(m.pads()[1].note == 41);
    CHECK(m.padName(m.pads()[1]) == "sampler 02 snare");
  });
}

TEST_CASE("Note rack: a pad is named after its file", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    QTemporaryDir dir;
    const auto path = dir.filePath("flower.png");
    QImage image{8, 8, QImage::Format_RGB32};
    image.fill(Qt::red);
    REQUIRE(image.save(path));
    if(dc.app.interfaces<Process::ProcessDropHandlerList>()
           .candidates(score::FilePath{path, path, path, "flower.png"})
           .empty())
      SKIP("nothing here shows images");
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    dropOnPads(m, {.note = 40}, mime, dc);
    REQUIRE(m.pads().size() == 1);
    CHECK(m.padName(m.pads()[0]) == "flower");
  });
}

TEST_CASE("Note rack editor: a pad on several notes", "[noterack][range][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 60, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(a);
    const auto one = score::test::save_as_json(doc);
    CHECK(!one.contains("NotesAbove"));

    int n = e.commands();
    const auto last = e.at({Part::UpTo});
    e.drag({last, last - QPointF{0., 30.}, last - QPointF{0., 72.}});
    CHECK(e.commands() == n + 1);
    CHECK(m.pad(a)->note == 36);
    CHECK(m.pad(a)->lastNote() == 48);
    CHECK(notesName(*m.pad(a)) == "C2 - C3");
    CHECK(score::test::save_as_json(doc).contains("NotesAbove"));
    stack.undo();
    CHECK(score::test::save_as_json(doc) == one);
    stack.redo();
    // Not under the first one
    e.drag({last, last + QPointF{0., 300.}});
    CHECK(m.pad(a)->lastNote() == 36);
    stack.undo();
    CHECK(m.pad(a)->lastNote() == 48);

    // They go with it, and are there again after the end of the keyboard
    const auto note = e.at({Part::Note});
    e.drag({note, note - QPointF{0., 24.}});
    CHECK(m.pad(a)->note == 40);
    CHECK(m.pad(a)->lastNote() == 52);
    auto p = *m.pad(a);
    p.note = 120;
    setPad(m, p, dc);
    CHECK(m.pad(a)->lastNote() == 127);
    stack.undo();
    swapNotes(m, a, b, dc);
    CHECK(m.pad(a)->lastNote() == 72);
    CHECK(m.pad(b)->lastNote() == 40);
    stack.undo();
    stack.undo();

    // The first note without a pad, but the squares over the first one are free
    CHECK(m.freeNote() == 49);
    CHECK(m.freePlace(37) == 37);

    e.twice({Part::UpTo});
    CHECK(m.pad(a)->lastNote() == 36);
    CHECK(m.freeNote() == 37);
    stack.undo();
  });
}

TEST_CASE("Note rack editor: the pads, their bar and the nodes share the height", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    addPad(m, -1, 38, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(a);
    const std::array fields{
        Part::Note, Part::UpTo, Part::Cuts, Part::Sends, Part::Gate};
    for(double width : {120., 200., 280., 420., 760., 1500.})
      for(double height : {100., 154., 182., 183., 250., 278., 279., 400., 640., 1400.})
      {
        CAPTURE(width, height);
        e.presenter->setWidth(width, width);
        e.presenter->setHeight(height);

        const QRectF all{0., 0., width, height};
        const QRectF pads{0., 0., width, e.view->padsHeight()};
        const auto nodes = e.view->nodesRect();
        const auto split = e.view->rect({Part::Split});
        REQUIRE(e.presenter->graphPresenter());
        CHECK(split.isEmpty() == (height < 183.));
        CHECK(nodes.isEmpty() == (height < 279.));
        if(!nodes.isEmpty())
          CHECK(nodes.height() >= 96.);
        QRectF last;
        for(int i = 0; i < 16; i++)
          last |= e.view->rect({Part::Pad, noteOf(2, i)});
        if(height >= 154.)
          CHECK(pads.contains(last));
        CHECK(last.right() >= width - 9.);

        std::vector<QRectF> seen;
        const auto check = [&](View::Hit h) {
          const auto r = e.view->rect(h);
          if(r.isEmpty())
            return false;
          INFO(int(h.part));
          CHECK(all.contains(r));
          CHECK(!pads.intersects(r));
          CHECK(!nodes.intersects(r));
          CHECK(e.view->hit(r.center()) == h);
          for(auto& other : seen)
            CHECK(!other.intersects(r));
          seen.push_back(r);
          return true;
        };
        CHECK(check({Part::Split}) == !split.isEmpty());
        for(auto part : {Part::Color, Part::Name, Part::Outlets, Part::Menu})
          CHECK(check({part}) == !split.isEmpty());
        // The first ones stay the longest
        bool there = !split.isEmpty();
        for(auto part : fields)
        {
          const bool shown = check({part});
          CHECK((there || !shown));
          there = shown;
        }
        if(width >= 760. && !split.isEmpty())
          CHECK(there);
      }
  });
}

TEST_CASE("Note rack editor: the bar under the pads is dragged", "[noterack][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make_rack(*doc);
    auto& dc = doc->context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto hollow = addPad(m, -1, 38, dc);
    Editor e{*doc, m};
    e.presenter->setWidth(1000., 1000.);
    e.presenter->setHeight(800.);
    e.view->selectPad(a);
    const int n = e.commands();
    const auto pads = [&] { return e.view->padsHeight(); };
    const auto drag = [&](double dy) {
      const auto from = e.at({Part::Split});
      e.drag({from, from + QPointF{0., dy / 2.}, from + QPointF{0., dy}});
    };
    CHECK(pads() == 360.);
    drag(100.);
    CHECK(pads() == 460.);
    CHECK(m.padsPart() == Approx(460. / 800.));
    REQUIRE(e.presenter->graphPresenter());
    const auto graph = [&] {
      QRectF res;
      for(auto item : e.view->childItems())
        if(auto v = dynamic_cast<Process::LayerView*>(item); v && v->isVisible())
          res = {v->pos(), QSizeF{v->width(), v->height()}};
      return res;
    };
    CHECK(graph() == e.view->nodesRect());

    // It stays there for another pad, with or without a graph
    for(const auto id : {hollow, a, 0})
    {
      e.view->selectPad(id);
      CHECK(pads() == 460.);
    }
    e.view->selectPad(a);
    drag(-2000.);
    CHECK(pads() == 154.);
    // As far as the nodes go, then without them
    drag(800. - 29. - 96. - 154. + 20.);
    CHECK(pads() == 800. - 29. - 96.);
    drag(80.);
    CHECK(pads() == 800. - 29.);
    CHECK(graph().isEmpty());
    drag(-200.);
    CHECK(pads() == 800. - 29. - 200.);
    CHECK(graph() == e.view->nodesRect());

    const auto from = e.at({Part::Split});
    e.mouse(QEvent::GraphicsSceneMousePress, from);
    e.mouse(QEvent::GraphicsSceneMouseMove, from - QPointF{0., 100.});
    CHECK(pads() == 471.);
    CHECK(e.presenter->deselectAll());
    CHECK(pads() == 571.);
    e.mouse(QEvent::GraphicsSceneMouseRelease, from);

    e.twice({Part::Split});
    CHECK(pads() == 360.);
    e.presenter->setHeight(1400.);
    CHECK(pads() == 442.);
    drag(100.);
    REQUIRE(pads() == 542.);

    // With the document, but no edit of it
    CHECK(e.commands() == n);
    for(auto copy :
        {score::test::reload_via_bytes(ctx, *doc), score::test::reload_via_json(ctx, *doc)})
    {
      REQUIRE(copy);
      const auto to = qobject_cast<Model*>(
          &score::test::base_interval(*copy).processes.at(m.id()));
      REQUIRE(to);
      CHECK(to->padsPart() == Approx(m.padsPart()));
    }
  });
}

TEST_CASE("Note rack editor: what a pad shows follows its size", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    Editor e{doc, m};
    const auto resize = [&](double w, double h, bool alone = true) {
      e.presenter->setWidth(4. * (w + 3.) + 28., 0.);
      e.presenter->setHeight(4. * (h + 3.) + 2. + (alone ? 29. : 0.));
      const auto r = e.view->rect({Part::Pad, 36, a});
      REQUIRE(r.size() == QSizeF{w, h});
    };
    m.setPadsPart(1.);
    const auto parts = [&] {
      std::vector<Part> res;
      const auto pad = e.view->rect({Part::Pad, 36, a});
      std::vector<QRectF> seen;
      for(auto part : {Part::PadMute, Part::PadSolo, Part::PadVolume, Part::PadPan})
        if(const auto r = e.view->rect({part, 36, a}); !r.isEmpty())
        {
          res.push_back(part);
          CHECK(pad.contains(r));
          CHECK(e.view->hit(r.center()) == View::Hit{part, 36, a});
          for(auto& other : seen)
            CHECK(!other.intersects(r));
          seen.push_back(r);
        }
      return res;
    };
    const std::vector all{Part::PadMute, Part::PadSolo, Part::PadVolume, Part::PadPan};
    resize(236., 96.);
    CHECK(parts() == all);
    resize(110., 36.);
    CHECK(parts() == all);
    resize(100., 36.);
    CHECK(parts() == std::vector{Part::PadMute, Part::PadSolo, Part::PadVolume});
    resize(80., 36.);
    CHECK(parts() == std::vector{Part::PadVolume});
    resize(60., 36.);
    CHECK(parts().empty());
    // What is on stays in sight, before the name
    auto p = *m.pad(a);
    p.mute = true;
    p.name = "A name that is cut";
    setPad(m, p, dc);
    CHECK(parts() == std::vector{Part::PadMute});
    p.solo = true;
    setPad(m, p, dc);
    CHECK(parts() == std::vector{Part::PadMute, Part::PadSolo});

    // However small, and told apart
    const auto accent = Process::GridStyle::instance().on.rgb();
    const auto lit = [&] {
      const auto r = e.view->rect({Part::Pad, 36, a});
      const auto img = e.picture({r.x() + 3., r.y(), r.width() - 3., std::min(r.height(), 20.)});
      int res = 0;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          res += img.pixel(x, y) == accent;
      return res;
    };
    for(const bool alone : {true, false})
      for(const double w : {100., 60., 43., 24., 14., 8.})
        for(const double h : {40., 24., 14., 9., 4.})
        {
          if(alone && h < 40.)
            continue;
          CAPTURE(alone, w, h);
          e.view->setAlone(alone);
          resize(w, h, alone);
          std::vector<QImage> seen;
          for(const auto& [mute, solo] :
              {std::pair{false, false}, {true, false}, {false, true}, {true, true}})
          {
            CAPTURE(mute, solo);
            p.mute = mute;
            p.solo = solo;
            setPad(m, p, dc);
            CHECK((lit() > 0) == (mute || solo));
            const auto now = e.picture(e.view->rect({Part::Pad, 36, a}));
            CHECK(!ossia::contains(seen, now));
            seen.push_back(now);
          }
          if(w >= 43. && h >= 14.)
          {
            const auto shown = parts();
            CHECK(ossia::contains(shown, Part::PadMute));
            CHECK(ossia::contains(shown, Part::PadSolo));
          }
        }
    e.view->setAlone(true);

    // In a slot, only that
    resize(236., 96.);
    e.view->setAlone(false);
    CHECK(parts() == std::vector{Part::PadMute, Part::PadSolo});
    p.mute = p.solo = false;
    setPad(m, p, dc);
    CHECK(parts().empty());
    CHECK(e.view->rect({Part::Split}).isEmpty());
    CHECK(e.view->rect({Part::Menu}).isEmpty());
  });
}

TEST_CASE("Note rack editor: a pad shows its sound", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    QTemporaryDir dir;
    const auto file = wav(dir, "saw.wav");
    const auto a = addPad(
        m, -1, 36, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), file, dc);
    addPad(m, -1, 37, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.presenter->setWidth(1000., 1000.);
    e.presenter->setHeight(800.);
    // How many colors there are between the name and the levels
    const auto colors = [&](int note) {
      const auto img = e.picture(
          e.view->rect({Part::Pad, note, 0}).adjusted(10., 20., -10., -18.));
      std::vector<QRgb> res;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(!ossia::contains(res, img.pixel(x, y)))
            res.push_back(img.pixel(x, y));
      return res.size();
    };
    REQUIRE(m.pad(a));
    CHECK(score::test::wait_until([&] { return colors(36) > 1; }, 5000));
    CHECK(colors(37) == 1);
  });
}

TEST_CASE("Note rack editor: a level of any pad is dragged, and shows its value", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 39, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(a);
    const int n = e.commands();
    const View::Hit volume{Part::PadVolume, 39, b};
    const auto r = e.view->rect({Part::Pad, 39, b});
    const QRectF name{r.x() + 5., r.y() + 3., 60., 13.};
    const auto before = e.picture(name);
    const auto from = e.at(volume);
    e.mouse(QEvent::GraphicsSceneMousePress, from);
    e.mouse(QEvent::GraphicsSceneMouseMove, from - QPointF{30., 0.});
    CHECK(e.view->selectedPad() == b);
    CHECK(m.pad(b)->volume < 1.f);
    CHECK(m.pad(a)->volume == 1.f);
    CHECK(e.picture(name) != before);
    e.mouse(QEvent::GraphicsSceneMouseRelease, from - QPointF{30., 0.});
    CHECK(e.picture(name) == before);
    CHECK(e.commands() == n + 1);
    e.view->selectPad(a);
    e.twice(volume);
    CHECK(m.pad(b)->volume == 1.f);
    CHECK(m.pad(a)->volume == 1.f);
    CHECK(e.view->selectedPad() == b);
  });
}

TEST_CASE("Note rack editor: the place that is selected takes what is dropped below", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addPad(m, -1, 36, js_key, bell(0.5), dc);
    Editor e{doc, m};
    REQUIRE(e.presenter->graphPresenter());
    CHECK(e.view->rect({Part::Nodes}).isEmpty());

    std::optional<uint8_t> asked;
    e.view->actions.newPad = [&](std::optional<uint8_t> note) { asked = note; };
    e.click({Part::Pad, 41});
    CHECK(asked == 41);
    CHECK(e.view->selectedPad() == 0);
    CHECK(e.view->selectedPlace() == 41);
    CHECK_FALSE(e.presenter->graphPresenter());
    CHECK(e.view->rect({Part::Menu}).isEmpty());
    asked.reset();
    e.click({Part::Nodes});
    CHECK(asked == 41);

    QMimeData mime;
    js(mime, bell(0.25));
    CHECK(e.drop(e.at({Part::Nodes}), mime));
    REQUIRE(m.pads().size() == 2);
    CHECK(m.pads()[1].note == 41);
    CHECK(e.view->selectedPad() == m.pads()[1].id);
    CHECK_FALSE(e.view->selectedPlace());
    CHECK(e.presenter->graphPresenter());

    // Out of sight, it is not selected
    e.click({Part::Pad, 43});
    e.click({Part::Bank, 5});
    CHECK_FALSE(e.view->selectedPlace());
  });
}

TEST_CASE("Note rack editor: what undo changes is shown", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 42, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.click({Part::Pad, 42, b});
    auto p = *m.pad(b);
    p.note = 90;
    setPad(m, p, dc);
    CHECK(e.view->bank() == bankOf(90));
    stack.undo();
    CHECK(e.view->bank() == bankOf(42));
    CHECK(e.view->selectedPad() == b);

    // Another setting leaves the bank that is shown
    e.click({Part::Bank, 5});
    p = *m.pad(b);
    p.mute = true;
    setPad(m, p, dc);
    CHECK(e.view->bank() == 5);

    e.view->selectPad(b);
    removePad(m, b, dc);
    CHECK(e.view->selectedPad() == 0);
    stack.undo();
    settle();
    CHECK(e.view->selectedPad() == b);
    CHECK(e.view->bank() == bankOf(42));
  });
}

TEST_CASE("Note rack editor: removing a pad leaves the bank that is shown", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto low = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto kept = addPad(m, -1, 84, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 86, js_key, bell(0.5), dc);
    Editor e{doc, m};
    const int bank = bankOf(84);
    REQUIRE(bank != bankOf(36));
    const auto same = [&] {
      settle();
      CHECK(e.view->bank() == bank);
    };
    e.click({Part::Bank, bank});
    e.click({Part::Pad, 86, b});

    const auto remove = [&](int way) {
      if(way == 0)
      {
        e.menu(e.pad(b), "Remove the pad");
        return;
      }
      if(way == 1)
      {
        e.view->setFocus();
        e.presenter->remove();
        return;
      }
      if(way == 2)
      {
        e.view->setFocus();
        e.presenter->cut();
        return;
      }
      removePad(m, b, dc);
    };
    for(int way = 0; way < 4; way++)
    {
      INFO("way " << way);
      e.view->selectPad(b);
      remove(way);
      same();
      REQUIRE_FALSE(m.pad(b));
      CHECK(e.view->selectedPad() == 0);
      stack.undo();
      same();
      REQUIRE(m.pad(b));
      stack.redo();
      same();
      stack.undo();
      same();
    }

    // Of another bank: added, removed, taken elsewhere
    e.view->selectPad(kept);
    removePad(m, low, dc);
    same();
    stack.undo();
    same();
    stack.redo();
    same();
    stack.undo();
    same();
    addPad(m, 0, 40, dc);
    same();
    auto p = *m.pad(low);
    p.note = 20;
    setPad(m, p, dc);
    same();
    CHECK(e.view->selectedPad() == kept);

    // Nor does a view that is made after it
    e.view->selectPad(b);
    removePad(m, b, dc);
    View other{m, nullptr};
    CHECK(other.bank() == bank);
  });
}

TEST_CASE("Note rack editor: an empty pad is dim, with its note", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto full = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto empty = addPad(m, -1, 37, dc);
    Editor e{doc, m};
    const auto picture = [&](int32_t id) {
      return e.picture(e.view->rect({Part::Pad, m.pad(id)->note, id}));
    };
    e.click({Part::Pad, 50});
    CHECK(!m.isEmpty(*m.pad(full)));
    CHECK(m.isEmpty(*m.pad(empty)));

    // How far the ink stands out from its own pad, in either direction.
    const auto body = [](const QImage& img) {
      // Between the accent stripe and the picture.
      return qGray(img.pixel(5, img.height() / 2));
    };
    const auto ink = [&](const QImage& img, const QRect& box, std::optional<int> on = {}) {
      REQUIRE(!box.isEmpty());
      REQUIRE(img.rect().contains(box));
      const int ground = on.value_or(body(img));
      int peak = 0;
      for(int y = box.top(); y <= box.bottom(); ++y)
        for(int x = box.left(); x <= box.right(); ++x)
          peak = std::max(peak, std::abs(qGray(img.pixel(x, y)) - ground));
      return peak;
    };
    const auto local = [&](int32_t id, Part part) {
      const auto note = m.pad(id)->note;
      const auto pad = e.view->rect({Part::Pad, note, id});
      return e.view->rect({part, note, id}).translated(-pad.topLeft()).toRect();
    };
    const auto unnamed = picture(empty);
    const auto active = picture(full);
    const int bg = qGray(Process::GridStyle::instance().background.rgb());
    CHECK(std::abs(body(unnamed) - bg) < std::abs(body(active) - bg));

    const auto title = local(empty, Part::PadPort);
    const auto volume = local(empty, Part::PadVolume);
    REQUIRE(!volume.isEmpty());
    const QRect note{
        title.left(), volume.top(), volume.left() - title.left(), volume.height()};
    auto name = local(full, Part::PadPort);
    name.setWidth(QFontMetrics{score::Skin::instance().Medium8Pt}.horizontalAdvance(
        m.padName(*m.pad(full))));
    const int dim = ink(unnamed, note);
    CHECK(dim > 40);
    CHECK(dim < ink(active, name) - 40);

    // The text of the help is not drawn
    CHECK(m.padName(*m.pad(empty)) == "(empty)");
    CHECK(ink(unnamed, title, qGray(unnamed.pixel(title.topLeft()))) == 0);
    auto p = *m.pad(empty);
    p.name = "(empty)";
    setPad(m, p, dc);
    const auto named = picture(empty);
    CHECK(named != unnamed);
    CHECK(ink(named, title) > 40);
    p.name.clear();
    setPad(m, p, dc);
    CHECK(picture(empty) == unnamed);

    p.note = 38;
    setPad(m, p, dc);
    CHECK(picture(empty).copy(note) != unnamed.copy(note));
    doc.commandStack().undo();
    CHECK(picture(empty).copy(note) == unnamed.copy(note));

    QGraphicsSceneHoverEvent over{QEvent::GraphicsSceneHoverMove};
    over.setPos(e.pad(empty));
    e.view->scene()->sendEvent(e.view, &over);
    CHECK(e.view->toolTip().contains("(empty)"));
  });
}

TEST_CASE("Note rack editor: a pad holds or toggles as the rack, or not", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 37, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(a);
    const auto field = [&] { return e.picture(e.view->rect({Part::Gate})); };
    const auto rack = [&](Gate gate) {
      const auto menu = e.popup({Part::Gate});
      const auto sub = menu->actions().back()->menu();
      REQUIRE(sub);
      sub->actions()[int(gate)]->trigger();
      menu->close();
      settle();
    };
    CHECK(m.gateOf(*m.pad(a)) == Gate::Hold);
    const auto held = field();

    rack(Gate::Toggle);
    CHECK(m.gate() == Gate::Toggle);
    CHECK(m.gateOf(*m.pad(a)) == Gate::Toggle);
    CHECK(field() != held);
    stack.undo();
    CHECK(m.gate() == Gate::Hold);
    CHECK(field() == held);
    stack.redo();

    // One of its own stays, and is not drawn as the one of the rack
    const auto as_rack = field();
    e.choose({Part::Gate}, "Toggle");
    CHECK(m.pad(a)->gate == Gate::Toggle);
    CHECK(field() != as_rack);
    rack(Gate::Hold);
    CHECK(m.gateOf(*m.pad(a)) == Gate::Toggle);
    CHECK(m.gateOf(*m.pad(b)) == Gate::Hold);
    e.choose({Part::Gate}, "As the rack: Hold");
    CHECK_FALSE(m.pad(a)->gate);

    // Without any pad there
    QMenu menu;
    e.action(menu, e.note(40), "Hold or toggle")->menu()->actions()[1]->trigger();
    CHECK(m.gate() == Gate::Toggle);
  });
}

TEST_CASE("Note rack editor: marks on the pads and the banks", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 60, js_key, bell(0.5), dc);
    const auto sound = addPad(m, -1, 37, js_key, QStringLiteral(R"_(import Score
Script {
  MidiInlet { id: notes; objectName: "notes" }
  AudioOutlet { id: out; objectName: "out" }
  tick: function(token, state) { }
})_"), dc);
    Editor e{doc, m};
    const auto pad = [&](int32_t id) {
      return e.picture(e.view->rect({Part::Pad, m.pad(id)->note, id}));
    };
    const auto bank = [&](int i) { return e.picture(e.view->rect({Part::Bank, i})); };
    const auto open = [&](bool on) {
      m.setLights(true, {.pads = {{0, on}, {0, on}, {0, on}}});
    };

    // Open: only where a hit opens and the next one closes
    open(false);
    auto before = pad(a);
    open(true);
    CHECK(pad(a) == before);
    auto p = *m.pad(a);
    p.gate = Gate::Toggle;
    setPad(m, p, dc);
    CHECK(pad(a) != before);
    open(false);
    CHECK(pad(a) == before);

    e.view->selectPad(sound);
    CHECK(!e.view->rect({Part::Gate}).isEmpty());
    const auto gate = eventPorts(e.graph(sound))[int(ossia::rack_event::gate)];
    REQUIRE(gate);

    // Of the solo, from any bank
    before = pad(a);
    const auto solo = bank(3), other = bank(4);
    p = *m.pad(b);
    p.solo = true;
    setPad(m, p, dc);
    CHECK(bank(3) != solo);
    CHECK(bank(4) == other);
    // On the bank that is shown too, which has the same color
    e.view->showBank(3);
    const auto shown = bank(3);
    p.solo = false;
    setPad(m, p, dc);
    const auto unmarked = bank(3);
    int marked_pixels = 0;
    for(int y = 0; y < shown.height(); y++)
      for(int x = 0; x < shown.width(); x++)
        marked_pixels
            += std::abs(qGray(shown.pixel(x, y)) - qGray(unmarked.pixel(x, y))) > 60;
    CHECK(marked_pixels > 4);
    p.solo = true;
    setPad(m, p, dc);
    e.view->selectPad(b);
    const auto marked = pad(b);
    p.solo = false;
    setPad(m, p, dc);
    CHECK(pad(b) != marked);

    // A note that no pad plays: its bank, its place, and the pad with nothing in it
    const auto dark = bank(5);
    auto lights = m.lights();
    lights.unanswered[noteOf(5, 3)] = 255;
    m.setLights(true, lights);
    CHECK(bank(5) != dark);
    CHECK(bank(4) == other);

    const auto hollow = addPad(m, -1, 41, dc);
    e.view->showBank(bankOf(41));
    const auto place
        = [&](int note) { return e.picture(e.view->rect({Part::Pad, note, 0})); };
    for(const auto pixels : std::array<std::function<QImage()>, 2>{
            [&] { return place(43); }, [&] { return pad(hollow); }})
    {
      m.setLights(true, {});
      const auto quiet = pixels();
      const auto next = place(42);
      lights = {};
      lights.unanswered[41] = lights.unanswered[43] = 255;
      m.setLights(true, lights);
      CHECK(pixels() != quiet);
      CHECK(place(42) == next);
    }
  });
}

TEST_CASE("Note rack editor: only the pads whose light changes are painted", "[noterack][ui][gui][paint]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    addPad(m, -1, 39, js_key, bell(0.5), dc);
    addPad(m, -1, 60, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(a);
    QGraphicsView view{e.view->scene()};
    view.setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    view.setSceneRect(e.view->sceneBoundingRect());
    view.resize(e.view->sceneBoundingRect().size().toSize());
    view.show();
    settle();
    const auto whole = e.view->width() * e.view->padsHeight();
    const auto cell = e.view->rect({Part::Pad, 36, a});
    const auto painted = [&](Model::Lights lights) {
      score::test::Repaints r{*view.viewport()};
      m.setLights(true, std::move(lights));
      score::test::run_events_for(50);
      return r.area();
    };
    painted({.pads = {{0}, {0}, {0}}});
    const auto one = painted({.pads = {{255}, {0}, {0}}});
    CHECK(one >= cell.width() * cell.height());
    CHECK(one < 0.2 * whole);
    const auto hidden = painted({.pads = {{255}, {0}, {255}}});
    CHECK(hidden > 0.);
    CHECK(hidden < cell.width() * cell.height());
    Model::Lights lights{.pads = {{255}, {0}, {255}}};
    lights.unanswered[37] = 200;
    CHECK(painted(lights) < 0.2 * whole);
    CHECK(painted({}) > 2. * cell.width() * cell.height());
  });
}

TEST_CASE("Note rack: the graph of a pad is all in sight", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 37, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(b);
    CommandDispatcher<>{dc.commandStack}.submit(
        new Process::MoveNodes{{e.inside(a)[0]}, {800., 200.}});
    e.view->selectPad(a);
    settle();
    score::test::run_events_for(100);
    const auto graph = dynamic_cast<Dataflow::HostPresenter*>(e.presenter->graphPresenter());
    REQUIRE(graph);
    int nodes = 0;
    Dataflow::HostView* shown{};
    for(auto item : e.view->childItems())
      if(auto v = dynamic_cast<Dataflow::HostView*>(item))
        shown = v;
    REQUIRE(shown);
    for(auto item : shown->content()->childItems())
      if(const auto node = dynamic_cast<Process::NodeItem*>(item))
      {
        nodes++;
        const auto r = shown->mapRectFromItem(node, node->contentRect());
        CAPTURE(r.x(), r.right(), r.bottom(), shown->width(), shown->height());
        CHECK(r.left() >= 0.);
        CHECK(r.right() <= shown->width());
      }
    CHECK(nodes == 3);
  });
}

TEST_CASE("Note rack: what leaves by an outlet is known", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 37, js_key, bell(0.5), dc);
    REQUIRE(insertInPad(m, a, js_key, half, dc));
    addPadOutlet(m, b, PortType::Audio, dc);
    Editor e{doc, m};
    const auto& ports = m.outletList();
    const auto of = [&](int32_t pad, int process) {
      return std::vector<const Process::Outlet*>{
          padPorts(*e.inside(pad)[process]).of(PortType::Audio).at(0)};
    };
    // The effect, not what goes into it
    CHECK(ports.leavingBy(*ports.main(PortType::Audio)) == of(a, 1));
    CHECK(ports.leavingBy(*ports.own(b, PortType::Audio)) == of(b, 0));
    const auto velocities = ports.leavingBy(*ports.main(PortType::Message));
    CHECK(velocities.size() == 2);
  });
}

TEST_CASE("Note rack editor: the S of a pad takes it out of solo", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, dc), b = addPad(m, -1, 37, dc);
    auto p = *m.pad(a);
    p.solo = true;
    setPad(m, p, dc);
    Editor e{doc, m};
    e.view->setAlone(false);
    e.view->selectPad(b);
    const auto solo = e.at({Part::PadSolo, 36, a});
    const int n = e.commands();
    e.drag({solo});
    CHECK_FALSE(m.pad(a)->solo);
    CHECK(e.commands() == n + 1);
    CHECK(e.view->message().isEmpty());
    CHECK(e.view->selectedPad() == a);
    doc.commandStack().undo();
    CHECK(m.pad(a)->solo);

    // Without the solo there is no button there
    p.solo = false;
    setPad(m, p, dc);
    e.view->selectPad(b);
    const int k = e.commands();
    e.drag({solo});
    CHECK(e.commands() == k);
    CHECK(e.view->selectedPad() == a);
  });
}

TEST_CASE("Note rack editor: a move says nothing", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, dc);
    addPad(m, -1, 37, dc);
    Editor e{doc, m};
    // Over an empty place, over a pad, then back where it was
    e.mouse(QEvent::GraphicsSceneMousePress, e.pad(a));
    for(int note : {38, 37, 36})
    {
      e.mouse(QEvent::GraphicsSceneMouseMove, e.note(note));
      CHECK(e.view->message().isEmpty());
    }
    e.mouse(QEvent::GraphicsSceneMouseRelease, e.pad(a));
    CHECK(m.pad(a)->note == 36);
    for(int note : {40, 37})
    {
      e.drag({e.pad(a), e.note(38), e.note(note)});
      REQUIRE(m.pad(a)->note == note);
      CHECK(e.view->message().isEmpty());
    }
  });
}

TEST_CASE("Note rack editor: the places at rest go up to the one after the last pad", "[noterack][ui][gui][paint]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    Editor e{doc, m};
    // At the top right, where there is no name
    const auto corner = [&](int note) {
      const auto r = e.view->rect({Part::Pad, note});
      const auto at = Process::GridStyle::emptyPlaceRect(r);
      return e.picture({at.right() - 9., at.y() - 1., 7., 7.});
    };
    // The first one of an empty rack
    CHECK(corner(36) != corner(37));
    CHECK(corner(37) == corner(38));
    // The highest bank wraps from 127 to 0.
    e.view->showBank(bankOf(127));
    CHECK(corner(116) != corner(117));
    CHECK(corner(0) == corner(117));
    e.view->showBank(bankOf(36));

    addPad(m, -1, 36, dc);
    addPad(m, -1, 39, dc);
    for(int note : {37, 38, 40})
    {
      CAPTURE(note);
      CHECK(corner(note) != corner(41));
    }
    CHECK(corner(41) == corner(42));
  });
}

TEST_CASE(
    "Note rack editor: the plus of a small place is alone in it", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    Editor e{doc, m};
    e.presenter->setWidth(1000., 1000.);
    const auto beside = [&](int note) {
      const auto r = e.view->rect({Part::Pad, note});
      // Between the corners of the place and its plus
      const auto img = e.picture(r.adjusted(12., 3., -r.width() / 2. - 8., -5.));
      std::vector<QRgb> colors;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(!ossia::contains(colors, img.pixel(x, y)))
            colors.push_back(img.pixel(x, y));
      return colors.size();
    };
    const auto hover = [&](QPointF pos) {
      QGraphicsSceneHoverEvent over{QEvent::GraphicsSceneHoverMove};
      over.setPos(pos);
      e.view->scene()->sendEvent(e.view, &over);
    };
    for(const auto [height, named] :
        {std::pair{e.presenter->minimumAloneHeight(), false}, std::pair{1000., true}})
    {
      e.presenter->setHeight(height);
      CAPTURE(height, e.view->rect({Part::Pad, 40}).height());
      hover(e.note(47));
      CHECK(beside(40) > 1);
      hover(e.note(40));
      CHECK((beside(40) > 1) == named);
    }
  });
}

//! The last one of the path in the title bar, by a click on it
static const Process::ProcessModel* endOfPath(score::Document& doc)
{
  auto bar = qobject_cast<Scenario::AddressBarWidget*>(
      doc.view()->centralViews().navigationWidget());
  REQUIRE(bar);
  QWidget* last{};
  for(auto w : bar->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
    if((w->focusPolicy() & Qt::TabFocus) && !w->isHidden())
      last = w;
  REQUIRE(last);
  const Process::ProcessModel* res{};
  auto c = QObject::connect(
      bar, &Scenario::AddressBarWidget::processSelected, bar,
      [&](Process::ProcessModel* p) { res = p; });
  score::test::keyClick(*last, Qt::Key_Return);
  QObject::disconnect(c);
  return res;
}

TEST_CASE("Note rack editor: a pad opens in the view of its rack", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 60, js_key, bell(0.5), dc);
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        doc);
    const auto graph = [&](int32_t id) { return m.graph(*m.pad(id)); };
    const int commands = doc.commandStack().size();

    // As from its icon, a menu, the inspector or the list of the objects
    Process::showFullView(*graph(b));
    score::test::run_events_for(300);
    CHECK(p->displayedProcess() == &m);
    {
      Editor e{doc, m};
      CHECK(e.view->selectedPad() == b);
      CHECK(e.view->bank() == bankOf(60));
      CHECK(endOfPath(doc) == graph(b));
      CHECK(dc.selectionStack.currentSelection().contains(graph(b)));

      // Another one while the rack is shown, and by a click in it
      Process::showFullView(*graph(a));
      score::test::run_events_for(100);
      CHECK(p->displayedProcess() == &m);
      CHECK(e.view->selectedPad() == a);
      CHECK(e.view->bank() == bankOf(36));
      CHECK(endOfPath(doc) == graph(a));
      e.view->selectPad(b);
      score::test::run_events_for(100);
      CHECK(endOfPath(doc) == graph(b));
    }

    // Out of it in one step
    p->goUpALevel();
    score::test::run_events_for(100);
    CHECK(!p->displayedProcess());
    CHECK(doc.commandStack().size() == commands);
  });
}

TEST_CASE("Note rack editor: another view shows the same pad", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    addPad(m, -1, 36, dc);
    const auto b = addPad(m, -1, 60, dc);
    const int n = doc.commandStack().size();
    {
      View compact{m, nullptr};
      compact.selectPad(m.pads().front().id);
      compact.selectPad(b);
    }
    Editor e{doc, m};
    CHECK(e.view->selectedPad() == b);
    CHECK(e.view->bank() == bankOf(60));
    e.view->selectPad(m.pads().front().id);
    {
      View compact{m, nullptr};
      CHECK(compact.selectedPad() == m.pads().front().id);
      compact.selectPad(b);
    }
    CHECK(doc.commandStack().size() == n);
    removePad(m, b, dc);
    View other{m, nullptr};
    CHECK(other.selectedPad() == 0);
    CHECK(other.bank() == bankOf(60));
  });
}

TEST_CASE("Note rack editor: a pad out of sight is not selected", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, dc);
    Editor e{doc, m};
    e.click({Part::Pad, 36, a});
    e.click({Part::Bank, 4});
    CHECK(e.view->bank() == 4);
    CHECK(e.view->selectedPad() == 0);
    const int n = e.commands();
    e.view->setFocus();
    e.presenter->remove();
    CHECK(e.commands() == n);
    CHECK(m.pad(a));
    // Another change does not bring the first one back
    auto p = *m.pad(a);
    p.mute = true;
    setPad(m, p, dc);
    CHECK(e.view->selectedPad() == 0);
    CHECK(e.view->bank() == 4);

    // While it is dragged it goes from one bank to the other
    e.click({Part::Bank, 2});
    e.mouse(QEvent::GraphicsSceneMousePress, e.pad(a));
    e.mouse(QEvent::GraphicsSceneMouseMove, e.at({Part::Bank, 3}));
    CHECK(e.view->bank() == 3);
    CHECK(e.view->selectedPad() == a);
    e.mouse(QEvent::GraphicsSceneMouseRelease, e.at({Part::Bank, 3}));
    CHECK(e.view->selectedPad() == a);
    CHECK(e.view->bank() == 2);
    e.mouse(QEvent::GraphicsSceneMousePress, e.pad(a));
    e.mouse(QEvent::GraphicsSceneMouseMove, e.at({Part::Bank, 3}));
    e.mouse(QEvent::GraphicsSceneMouseMove, e.note(52));
    e.mouse(QEvent::GraphicsSceneMouseRelease, e.note(52));
    CHECK(m.pad(a)->note == 52);
    CHECK(e.view->selectedPad() == a);
  });
}

TEST_CASE("Note rack editor: the keys of the clips are for its pads", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, dc);
    addPad(m, -1, 38, dc);
    Editor e{doc, m};
    e.view->setFocus();
    const auto press = [&](int key, Qt::KeyboardModifiers mods = {}) {
      QKeyEvent ask{QEvent::ShortcutOverride, key, mods};
      ask.setAccepted(false);
      e.view->scene()->sendEvent(e.view, &ask);
      QKeyEvent ev{QEvent::KeyPress, key, mods};
      ev.setAccepted(false);
      e.view->scene()->sendEvent(e.view, &ev);
      CHECK(ask.isAccepted() == ev.isAccepted());
      return ev.isAccepted();
    };
    e.view->selectPad(a);
    const int n = e.commands();
    CHECK(press(Qt::Key_M));
    CHECK(m.pad(a)->mute);
    CHECK(e.commands() == n + 1);
    CHECK(press(Qt::Key_M));
    CHECK_FALSE(m.pad(a)->mute);
    CHECK_FALSE(press(Qt::Key_M, Qt::ControlModifier));
    CHECK_FALSE(press(Qt::Key_D));
    CHECK(e.commands() == n + 2);

    CHECK(press(Qt::Key_D, Qt::ControlModifier));
    CHECK(e.commands() == n + 3);
    REQUIRE(m.pads().size() == 3);
    const auto copy = e.view->selectedPad();
    CHECK(copy != a);
    CHECK(m.pad(copy));
    CHECK(press(Qt::Key_D, Qt::ControlModifier));
    CHECK(m.pads().size() == 4);

    QMenu menu;
    e.presenter->fillContextMenu(
        menu, {}, e.view->mapToScene(e.pad(a)),
        dc.app.applicationPlugin<Process::ApplicationPlugin>()
            .layerContextMenuRegistrar());
    const auto keyOf = [&](const char* action) {
      for(auto act : menu.actions())
        if(act->text() == QLatin1String(action))
          return act->shortcut();
      FAIL("no such action: " << action);
      return QKeySequence{};
    };
    CHECK(keyOf("Rename the pad") == QKeySequence{Qt::Key_F2});
    CHECK(keyOf("Mute") == QKeySequence{Qt::Key_M});
    CHECK(keyOf("Duplicate the pad") == QKeySequence{Qt::CTRL | Qt::Key_D});
    CHECK(keyOf("Copy the pad") == QKeySequence{QKeySequence::Copy});
    CHECK(keyOf("Remove the pad") == QKeySequence{QKeySequence::Delete});
  });
}

TEST_CASE("Note rack editor: from a pad to the next with the keyboard", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 37, dc);
    const auto c = addPad(m, -1, 52, dc);
    const auto d = addPad(m, -1, 37, dc);
    Editor e{doc, m};
    int played = 0;
    QObject::connect(&m, &Model::playAsked, e.view, [&] { played++; });
    std::optional<uint8_t> asked;
    int32_t filled = 0;
    e.view->actions.newPad = [&](std::optional<uint8_t> n) { asked = n; };
    e.view->actions.addTo = [&](int32_t id) { filled = id; };
    e.view->setFocus();
    const auto press = [&](int key, Qt::KeyboardModifiers mods = {}) {
      QKeyEvent ask{QEvent::ShortcutOverride, key, mods};
      ask.setAccepted(false);
      e.view->scene()->sendEvent(e.view, &ask);
      QKeyEvent ev{QEvent::KeyPress, key, mods};
      ev.setAccepted(false);
      e.view->scene()->sendEvent(e.view, &ev);
      CHECK(ask.isAccepted() == ev.isAccepted());
      return ev.isAccepted();
    };
    e.view->selectPad(a);
    const int n = e.commands();
    e.view->setMessage("Something about the pad");
    CHECK(press(Qt::Key_Right));
    CHECK(e.view->message().isEmpty());
    CHECK(e.view->selectedPad() == b);
    // Two on one note
    CHECK(press(Qt::Key_Right));
    CHECK(e.view->selectedPad() == d);
    CHECK(press(Qt::Key_Right));
    CHECK(e.view->selectedPad() == 0);
    e.presenter->remove();
    CHECK(e.commands() == n);
    // Return stops the score, here as elsewhere
    CHECK_FALSE(press(Qt::Key_Return));
    CHECK(press(Qt::Key_Left));
    CHECK(e.view->selectedPad() == d);
    CHECK_FALSE(press(Qt::Key_Return));
    CHECK_FALSE(press(Qt::Key_Enter));
    CHECK(press(Qt::Key_Left));
    CHECK(press(Qt::Key_Left));
    CHECK(e.view->selectedPad() == a);
    // It stops at the edges
    CHECK(press(Qt::Key_Left));
    CHECK(e.view->selectedPad() == a);

    // Up, to the next bank
    for(int i = 0; i < 4; i++)
      CHECK(press(Qt::Key_Up));
    CHECK(e.view->bank() == 3);
    CHECK(e.view->selectedPad() == c);
    for(int i = 0; i < 4; i++)
      CHECK(press(Qt::Key_Down));
    CHECK(e.view->bank() == 2);
    CHECK(e.view->selectedPad() == a);

    CHECK_FALSE(press(Qt::Key_Up, Qt::AltModifier));
    CHECK_FALSE(press(Qt::Key_A));
    CHECK(played == 0);
    CHECK(e.commands() == n);

    CHECK_FALSE(press(Qt::Key_Return));
    CHECK(!asked);
    CHECK(filled == 0);
    e.view->actions.open(a);
    score::test::run_events_for(200);
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        doc);
    CHECK(p->displayedProcess() == &m);
    CHECK(m.shownChild() == m.graph(*m.pad(a)));
  });
}

TEST_CASE("Note rack: the outputs of a pad are after what it plays", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto wide = [](int controls) {
      QString knobs;
      for(int i = 0; i < controls; i++)
        knobs += QStringLiteral(
                     "  FloatSlider { objectName: \"A parameter with a long name %1\"; "
                     "min: 0; max: 1; init: 0.5 }\n")
                     .arg(i);
      return QStringLiteral(
                 "import Score\nScript {\n  MidiInlet { objectName: \"in\" }\n"
                 "%1  AudioOutlet { objectName: \"a rather long audio output\" }\n"
                 "  tick: function(token, state) { }\n}")
          .arg(knobs);
    };
    std::vector<int32_t> pads;
    for(int controls : {0, 1, 3, 12, 40})
      pads.push_back(
          addPad(m, -1, 36 + int(pads.size()), js_key, wide(controls), dc));
    pads.push_back(addPad(m, -1, 60, js_key, bell(0.5), dc));
    // After what is there
    placeInPad(m, pads[1], EffectSequencer::NewEffect{js_key, half}, dc);
    Editor e{doc, m};
    for(const auto pad : pads)
    {
      e.view->selectPad(pad);
      score::test::run_events_for(100);
      Dataflow::HostView* shown{};
      for(auto item : e.view->childItems())
        if(auto v = dynamic_cast<Dataflow::HostView*>(item))
          shown = v;
      REQUIRE(shown);
      const auto outputs = e.graph(pad).portsNode(false);
      REQUIRE(outputs);
      std::optional<QRectF> last;
      double right = -1e6;
      for(auto item : shown->content()->childItems())
        if(const auto node = dynamic_cast<Process::NodeItem*>(item))
        {
          const auto r = shown->content()->mapRectFromItem(node, node->contentRect());
          if(&node->model() == outputs)
            last = r;
          else
            right = std::max(right, r.right());
        }
      REQUIRE(last);
      CAPTURE(pad, right);
      CHECK(last->left() >= right + 20.);
      CHECK(last->left() <= right + 150.);
    }

    // In a graph that nobody looked at yet
    auto nodal = qobject_cast<Nodal::Model*>(score::test::add_process(
        doc,
        QString::fromUtf8(
            score::uuids::toByteArray(Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
        {}));
    REQUIRE(nodal);
    Scenario::Command::Macro add{new Scenario::Command::DropChildProcesses, dc};
    const auto child = add.createChildProcess(*nodal, js_key, wide(3), {200., 40.});
    add.commit();
    REQUIRE(child);
    CommandDispatcher<>{dc.commandStack}.submit(
        nodal->userPortList().makeAdd(false, PortType::Audio, {}));
    REQUIRE(nodal->portsNode(false));
    CHECK(
        nodal->portsNode(false)->position().x()
        >= child->position().x() + Scenario::nodeRect(*child, dc).right() + 20.);
  });
}

TEST_CASE("Note rack: the outlet of a pad is named after it", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    addPadOutlet(m, a, PortType::Audio, dc);
    addPadOutlet(m, a, PortType::Message, dc);
    const auto audio = [&] { return m.outletList().own(a, PortType::Audio); };
    const auto value = [&] { return m.outletList().own(a, PortType::Message); };
    const auto rename = [&](const QString& name) {
      auto p = *m.pad(a);
      p.name = name;
      setPad(m, p, dc);
    };
    const auto first = m.padName(*m.pad(a));
    CHECK(audio()->name() == first + " Audio");
    CHECK(audio()->description().contains(first));
    CHECK(audio()->description().contains("C2"));

    rename("Ride");
    CHECK(audio()->name() == "Ride Audio");
    CHECK(audio()->description().contains("Ride"));
    auto p = *m.pad(a);
    p.note = 40;
    setPad(m, p, dc);
    CHECK(audio()->description().contains("E2"));
    CHECK(audio()->name() == "Ride Audio");

    // One that was typed stays
    CommandDispatcher<>{dc.commandStack}.submit(
        m.outletList().makeRename(*value(), "To the lights"));
    rename("Crash");
    CHECK(audio()->name() == "Crash Audio");
    CHECK(value()->name() == "To the lights");
    CHECK(value()->description().contains("Crash"));

    for(auto* copy :
        {score::test::reload_via_bytes(dc.app, doc),
         score::test::reload_via_json(dc.app, doc)})
    {
      REQUIRE(copy);
      auto rack = copy->model().findChild<Model*>();
      REQUIRE(rack);
      auto pad = *rack->pad(a);
      pad.name = "China";
      setPad(*rack, pad, copy->context());
      CHECK(rack->outletList().own(a, PortType::Audio)->name() == "China Audio");
      CHECK(rack->outletList().own(a, PortType::Message)->name() == "To the lights");
    }

    // With the pad
    removePad(m, a, dc);
    stack.undo();
    REQUIRE(audio());
    CHECK(audio()->name() == "Crash Audio");
    rename("Tom");
    CHECK(audio()->name() == "Tom Audio");
    CHECK(value()->name() == "To the lights");
    stack.undo();
    stack.undo();
    CHECK(audio()->name() == "Ride Audio");
    stack.undo();
    CHECK(value()->name() == "Ride Value");
    stack.undo();
    stack.undo();
    CHECK(audio()->name() == first + " Audio");
    CHECK(value()->name() == first + " Value");

    // Without a name of its own, it has the one of what it plays
    Editor e{doc, m};
    CommandDispatcher<>{dc.commandStack}.submit(
        new Scenario::Command::ChangeElementName<Process::ProcessModel>{
            *e.inside(a)[0], "Bell"});
    CHECK(audio()->name() == "Bell Audio");
    stack.undo();
    CHECK(audio()->name() == first + " Audio");
  });
}

TEST_CASE("Note rack: an outlet is added to the pad that is chosen", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, bell(0.5), dc);
    for(auto [id, name] : {std::pair{a, "Kick"}, std::pair{b, "Snare"}})
    {
      auto p = *m.pad(id);
      p.name = name;
      setPad(m, p, dc);
    }
    Process::PortListWidget list{m, dc, nullptr};
    const auto offered = [&] {
      auto button = list.findChild<QToolButton*>("AddOutput");
      REQUIRE(button);
      REQUIRE(button->menu());
      button->menu()->aboutToShow();
      return button->menu()->actions();
    };
    const auto texts = [&] {
      QStringList res;
      for(auto act : offered())
        if(!act->isSeparator())
          res << act->text();
      return res;
    };
    const auto choice = [](const char* pad, const char* type) {
      return QStringLiteral("%1 \u2192 %2").arg(pad, type);
    };
    CHECK(
        texts()
        == QStringList{
            choice("Kick (C2)", "Audio"), choice("Kick (C2)", "Value"),
            choice("Snare (D2)", "Audio"), choice("Snare (D2)", "Value")});
    const int n = doc.commandStack().size();
    for(auto act : offered())
      if(act->text() == choice("Snare (D2)", "Audio"))
        act->trigger();
    settle();
    CHECK(doc.commandStack().size() == n + 1);
    CHECK(m.outletList().own(b, PortType::Audio));
    CHECK_FALSE(m.outletList().own(a, PortType::Audio));
    CHECK_FALSE(texts().contains(choice("Snare (D2)", "Audio")));
    CHECK(texts().contains(choice("Kick (C2)", "Audio")));

    // A pad renamed since
    auto p = *m.pad(a);
    p.name = "Tom";
    setPad(m, p, dc);
    CHECK(texts().contains(choice("Tom (C2)", "Audio")));

    // What cannot be removed says so
    const auto button = [&](const QString& name) -> QToolButton* {
      for(auto edit : list.findChildren<QLineEdit*>("PortName"))
        if(edit->text() == name)
          return edit->parentWidget()->findChild<QToolButton*>("RemovePort");
      return nullptr;
    };
    const auto main = button("Audio Out"), own = button("Snare Audio");
    REQUIRE(main);
    REQUIRE(own);
    CHECK_FALSE(main->isEnabled());
    CHECK(main->toolTip() != own->toolTip());
    CHECK(own->isEnabled());
    own->click();
    settle();
    CHECK_FALSE(m.outletList().own(b, PortType::Audio));
  });
}

TEST_CASE("Note rack editor: the volume is in decibels", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, doc.context());
    Editor e{doc, m};
    e.view->selectPad(a);
    settle();
    const auto bar = e.view->rect({Part::PadVolume, 36, a});
    const auto volume = [&] { return m.pad(a)->volume; };
    const auto db = [&] { return ossia::detail::LinearGainToDecibels(volume()); };
    const auto at = [&](double dx) { return bar.center() + QPointF{dx, 0.}; };
    // The pixels before the drag starts do not count
    const auto after = [&](double dx) {
      return (dx + std::copysign(Process::LevelDrag::threshold, -dx)) * -score::GainScale::silence_db
             / std::max(bar.width(), Process::LevelDrag::min_travel);
    };
    REQUIRE(volume() == 1.f);
    int n = stack.currentIndex();

    // Pressed anywhere
    for(const auto x : {bar.left() + 2., bar.center().x(), bar.right() - 2.})
      e.drag({{x, bar.center().y()}, {x + 1., bar.center().y()}});
    CHECK(volume() == 1.f);
    CHECK(stack.currentIndex() == n);

    e.drag({at(0.), at(-5.), at(-15.), at(-23.)});
    CHECK(db() == Catch::Approx(after(-23.)));
    CHECK(stack.currentIndex() == n + 1);
    CHECK(e.view->toolTip().contains(score::gainToText(volume())));
    // From where it was
    const double before = db();
    e.drag({at(-10.), at(0.), at(3.)});
    CHECK(db() == Catch::Approx(before + after(13.)));
    CHECK(stack.currentIndex() == n + 2);
    // Up to 0 dB, and there and back is no step
    e.drag({at(0.), at(500.)});
    CHECK(volume() == 1.f);
    CHECK(stack.currentIndex() == n + 3);
    e.drag({at(0.), at(-20.), at(0.), at(20.)});
    CHECK(volume() == 1.f);
    CHECK(stack.currentIndex() == n + 3);
    e.drag({at(0.), at(-500.)});
    CHECK(volume() == 0.f);
    CHECK(e.view->toolTip().contains("-inf dB"));
    stack.undo();
    CHECK(volume() == 1.f);
    n = stack.currentIndex();

    // Escape
    e.mouse(QEvent::GraphicsSceneMousePress, at(0.));
    e.mouse(QEvent::GraphicsSceneMouseMove, at(-20.));
    CHECK(volume() < 1.f);
    CHECK(e.presenter->deselectAll());
    CHECK(volume() == 1.f);
    e.mouse(QEvent::GraphicsSceneMouseMove, at(-30.));
    e.mouse(QEvent::GraphicsSceneMouseRelease, at(-30.));
    CHECK(volume() == 1.f);
    CHECK(stack.currentIndex() == n);

    // Typed
    const auto type = [&](const char* text, int end = Qt::Key_Return) {
      e.menu(bar.center(), "Type a value...");
      e.type(text, end);
    };
    type("-6");
    CHECK(db() == Catch::Approx(-6.));
    CHECK(stack.currentIndex() == n + 1);
    type("-1,5 dB");
    CHECK(db() == Catch::Approx(-1.5));
    type("12");
    CHECK(volume() == 1.f);
    type("-inf");
    CHECK(volume() == 0.f);
    CHECK(stack.currentIndex() == n + 4);
    type("loud");
    type("-3", Qt::Key_Escape);
    CHECK(volume() == 0.f);
    CHECK(stack.currentIndex() == n + 4);

    const auto twice = [&] {
      e.drag({at(-8.)});
      e.mouse(QEvent::GraphicsSceneMouseDoubleClick, at(-8.));
      e.mouse(QEvent::GraphicsSceneMouseRelease, at(-8.));
    };
    twice();
    CHECK(volume() == 1.f);
    CHECK(stack.currentIndex() == n + 5);
    twice();
    CHECK(stack.currentIndex() == n + 5);
    stack.undo();
    CHECK(volume() == 0.f);
  });
}

TEST_CASE("Note rack editor: the pan is set as the volume", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, doc.context());
    Editor e{doc, m};
    e.view->selectPad(a);
    settle();
    const auto hit = [&](Part part) { return View::Hit{part, 36, a}; };
    const auto value = [&](Part) { return m.pad(a)->pan; };
    struct Case
    {
      Part part;
      float initial, range;
      QString shown, typed;
      float value;
      QString shownTyped, beyond;
    };
    for(const auto& c : std::initializer_list<Case>{{Part::PadPan, 0.f, 2.f, "L 50", "R 30", 0.3f, "R 30", "L 400"}})
    {
      INFO(c.typed.toStdString());
      const auto bar = e.view->rect(hit(c.part));
      const auto at = [&](double dx) { return bar.center() + QPointF{dx, 0.}; };
      const auto tip = [&] { return e.view->toolTip(); };
      // The pixels before the drag starts do not count
      const auto after = [&](double dx) {
        return c.range * (dx + std::copysign(Process::LevelDrag::threshold, -dx))
               / std::max(bar.width(), Process::LevelDrag::min_travel);
      };
      REQUIRE(value(c.part) == c.initial);
      int n = stack.currentIndex();

      for(const auto x : {bar.left() + 2., bar.center().x(), bar.right() - 2.})
        e.drag({{x, bar.center().y()}, {x + 2., bar.center().y()}});
      CHECK(value(c.part) == c.initial);
      CHECK(stack.currentIndex() == n);

      e.drag({at(0.), at(-5.), at(-15.), at(-33.)});
      const float dragged = value(c.part);
      CHECK(dragged == Catch::Approx(c.initial + after(-33.)));
      CHECK(tip().contains(c.shown));
      CHECK(stack.currentIndex() == n + 1);
      e.drag({at(-10.), at(3.)});
      CHECK(value(c.part) == Catch::Approx(dragged + after(13.)));
      CHECK(stack.currentIndex() == n + 2);
      // There and back is no step
      const float before = value(c.part);
      e.drag({at(0.), at(-20.), at(20.), at(1.)});
      CHECK(value(c.part) == before);
      CHECK(stack.currentIndex() == n + 2);
      e.drag({at(0.), at(-500.)});
      CHECK(value(c.part) == 1.f - c.range);
      e.drag({at(0.), at(900.)});
      CHECK(value(c.part) == 1.f);
      CHECK(stack.currentIndex() == n + 4);
      while(stack.currentIndex() > n)
        stack.undo();
      CHECK(value(c.part) == c.initial);

      e.mouse(QEvent::GraphicsSceneMousePress, at(0.));
      e.mouse(QEvent::GraphicsSceneMouseMove, at(-20.));
      CHECK(value(c.part) < c.initial);
      CHECK(e.presenter->deselectAll());
      CHECK(value(c.part) == c.initial);
      e.mouse(QEvent::GraphicsSceneMouseRelease, at(-20.));
      CHECK(value(c.part) == c.initial);
      CHECK(stack.currentIndex() == n);

      const auto type = [&](const QString& text) {
        e.menu(bar.center(), "Type a value...");
        e.type(text);
      };
      type(c.typed);
      CHECK(value(c.part) == Catch::Approx(c.value));
      CHECK(tip().contains(c.shownTyped));
      type("much");
      CHECK(value(c.part) == Catch::Approx(c.value));
      CHECK(stack.currentIndex() == n + 1);
      type(c.beyond);
      CHECK(value(c.part) == 1.f - c.range);
      CHECK(stack.currentIndex() == n + 2);

      const auto twice = [&] {
        e.drag({at(-8.)});
        e.mouse(QEvent::GraphicsSceneMouseDoubleClick, at(-8.));
        e.mouse(QEvent::GraphicsSceneMouseRelease, at(-8.));
      };
      twice();
      CHECK(value(c.part) == c.initial);
      twice();
      CHECK(stack.currentIndex() == n + 3);
    }
  });
}

TEST_CASE("Note rack: what could not be dropped is told on the pads", "[noterack][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Editor e{*doc, make_rack(*doc)};
    e.view->setMessage({});
    const QRectF pads{0., 0., e.view->width(), e.view->padsHeight()};
    const auto before = e.picture(pads);
    CHECK(e.picture(pads) == before);
    e.view->setMessage("Nothing here can go on a pad");
    CHECK(e.picture(pads) != before);
    e.view->setMessage({});
    CHECK(e.picture(pads) == before);
  });
}

TEST_CASE("Note rack: what the picker gave has the name it has there", "[noterack][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    Editor e{doc, m};
    Library::PickedProcess p;
    p.key = js_key;
    p.customData = bell(0.5);
    p.name = "Small bell";
    const int before = e.commands();
    e.presenter->addPicked(43, p);
    settle();
    REQUIRE(m.pads().size() == 1);
    const auto pad = m.pads()[0].id;
    CHECK(m.padName(m.pads()[0]) == "Small bell");
    CHECK(e.commands() == before + 1);

    p.customData = half;
    p.name = "Half";
    e.presenter->addPickedTo(pad, p);
    settle();
    CHECK(e.commands() == before + 2);
    CHECK(ossia::any_of(e.inside(pad), [](const Process::ProcessModel* proc) {
      return proc->metadata().getName() == "Half";
    }));
    CHECK(m.padName(m.pads()[0]) == "Small bell");
  });
}

TEST_CASE("Note rack: the notes port of the node is beside its pages", "[noterack][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make_rack(*doc);
    auto p = score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(p);
    p->setNodalMode(true);
    score::test::run_events_for(200);

    const View* view{};
    const Dataflow::PortItem* port{};
    for(auto item : p->view().scene().items())
    {
      if(auto v = dynamic_cast<const View*>(item))
        view = v;
      else if(auto i = dynamic_cast<const Dataflow::PortItem*>(item);
              i && &i->port() == m.inlets()[0])
        port = i;
    }
    REQUIRE(view);
    REQUIRE(port);
    const double right = view->mapFromScene(port->sceneCenter()).x()
                         + Dataflow::PortItem::hitRadius;
    for(int bank = 0; bank < 8; bank++)
    {
      const auto r = view->rect({Part::Bank, bank});
      CAPTURE(bank, right, r.left());
      CHECK(r.left() >= right + 1.);
      CHECK(
          r.width()
          >= QFontMetricsF{score::Skin::instance().Medium7Pt}.horizontalAdvance("G#8"));
    }
  });
}

TEST_CASE("Note rack editor: M and S have the color of what is on", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto id = addPad(m, -1, 36, dc);
    Editor e{doc, m};
    e.view->selectPad(id);
    const auto ground = [&](Part part) {
      return e.picture(e.view->rect({part, 36, id})).pixelColor(3, 3);
    };
    const auto on = Process::GridStyle::instance().on;
    const auto off = ground(Part::PadMute);
    CHECK(off != on);
    CHECK(ground(Part::PadSolo) == off);
    auto p = *m.pad(id);
    p.mute = p.solo = true;
    setPad(m, p, dc);
    CHECK(ground(Part::PadMute) == on);
    CHECK(ground(Part::PadSolo) == on);
  });
}

TEST_CASE("Note rack: Tab before an inlet offers one, cabled", "[noterack][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using enum Process::PortType;
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    const auto key = Metadata<ConcreteKey_k, Model>::get();
    const auto descriptor
        = ctx.interfaces<Process::ProcessFactoryList>().get(key)->descriptor({});
    REQUIRE(descriptor.outlets);
    CHECK(descriptor.outlets->empty());
    for(const auto type : {Audio, Message, Texture, Geometry})
      CHECK(ossia::contains(descriptor.outletsOnDemand, type));
    CHECK_FALSE(ossia::contains(descriptor.outletsOnDemand, Midi));

    auto& interval = score::test::base_interval(*doc);
    const auto sink = score::test::add_process(
        *doc, "846a5de5-47f9-46c5-a898-013cb20951d0", half);
    REQUIRE(sink);
    const auto in = Scenario::firstInletOfType(*sink, Audio);
    REQUIRE(in);
    const auto before = interval.processes.size();
    Scenario::createProcessBeforePort(
        *presenter, Process::ProcessData{key, {}, {}}, {}, {}, *sink, *in);
    REQUIRE(interval.processes.size() == before + 1);
    const auto rack = [&](score::Document& d) -> Model& {
      Model* made{};
      for(auto& p : score::test::base_interval(d).processes)
        if(auto m = qobject_cast<Model*>(&p))
          made = m;
      REQUIRE(made);
      return *made;
    };
    const auto cabled = [&](score::Document& d) {
      auto& m = rack(d);
      REQUIRE(m.outlets().size() == 1);
      CHECK(m.outlets()[0]->type() == Audio);
      CHECK(m.outlets()[0]->cables().size() == 1);
      CHECK(m.outletList().main(Audio) == m.outlets()[0]);
    };
    cabled(*doc);
    CHECK(in->cables().size() == 1);

    // What a pad makes goes in the same one
    addPad(rack(*doc), -1, 36, js_key, bell(1.), dc);
    CHECK(rack(*doc).outletList().main(Audio)->cables().size() == 1);
    stack.undo();
    cabled(*doc);

    for(auto copy :
        {score::test::reload_via_bytes(ctx, *doc),
         score::test::reload_via_json(ctx, *doc)})
    {
      REQUIRE(copy);
      cabled(*copy);
    }

    stack.undo();
    CHECK(in->cables().empty());
    CHECK(interval.processes.size() == before);
    stack.redo();
    cabled(*doc);

    // It goes with its only cable, and comes back with it
    auto& m = rack(*doc);
    CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::RemoveCable{
        score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc),
        *cables(*doc).begin()});
    CHECK(in->cables().empty());
    for(auto o : m.outlets())
      CHECK_FALSE(static_cast<Process::AudioOutlet*>(o)->propagate());
    stack.undo();
    cabled(*doc);
  });
}

TEST_CASE("Note rack: an outlet that is only cabled goes with its cable", "[noterack][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    using enum Process::PortType;
    auto& stack = doc.commandStack();
    auto& ctx = doc.context();
    CHECK(Scenario::firstOutletOfType(m, Midi) == nullptr);
    for(const auto type : {Audio, Message, Texture, Geometry})
    {
      const auto out = Scenario::firstOutletOfType(m, type);
      REQUIRE(out);
      CHECK(out->type() == type);
      CHECK(m.outlets().empty());
    }
    const auto out = Scenario::firstOutletOfType(m, Audio);
    const auto address = [&](const char* text) {
      CommandDispatcher<>{ctx.commandStack}.submit(new Process::ChangePortAddress{
          *out, *State::parseAddressAccessor(text)});
    };
    address("a:/b");
    CHECK(m.outlets() == Process::Outlets{const_cast<Process::Outlet*>(out)});
    stack.undo();
    CHECK(m.outlets().empty());
    stack.redo();
    CHECK(m.outlets().size() == 1);
    // A pad uses it, then no longer
    addPad(m, -1, 36, js_key, bell(1.), ctx);
    CHECK(m.outletList().main(Audio) == out);
    stack.undo();
    CHECK(m.outletList().main(Audio) == out);
    stack.undo();
    CHECK(m.outlets().empty());

    // Taken from the list by hand, it can be asked again
    stack.redo();
    CommandDispatcher<>{ctx.commandStack}.submit(m.userPorts()->makeRemove(*out));
    CHECK(m.outlets().empty());
    CHECK(Scenario::firstOutletOfType(m, Audio));
    stack.undo();
    REQUIRE(m.outlets().size() == 1);
    CHECK(m.outlets()[0]->address().isSet());
    CHECK(
        ossia::count_if(
            m.findChildren<Process::Outlet*>(),
            [](auto o) { return o->type() == Audio; })
        == 1);
  });
}

TEST_CASE("Note rack: the list of an empty pad begins with a sound file", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    // That of the desktop cannot be answered
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    auto& dc = doc.context();
    QTemporaryDir dir;
    const auto kick = wav(dir, "kick.wav");
    Editor e{doc, m};
    const auto listed = [&](int32_t note) {
      REQUIRE(e.view->addProcessAt(e.view->mapToScene(e.note(note))));
      settle();
      for(auto w : QApplication::allWidgets())
        if(auto p = dynamic_cast<Library::ProcessPicker*>(w); p && p->isVisible())
          return p;
      FAIL("no list");
      return (Library::ProcessPicker*)nullptr;
    };
    const auto name = QStringLiteral("Sound file...");
    auto& samplers = dc.app.interfaces<PadSamplerList>();
    if(!samplers.find(kick, dc.app))
    {
      // Nothing plays it
      const auto p = listed(41);
      REQUIRE(!p->processes().isEmpty());
      CHECK(!p->processes().contains(name));
      p->close();
      settle();
      const_cast<PadSamplerList&>(samplers).insert(std::make_unique<ScriptSampler>());
    }

    const int n = e.commands();
    const auto answer = [&](std::function<void(QFileDialog&)> f) {
      bool asked = false;
      QTimer t;
      QObject::connect(&t, &QTimer::timeout, [&] {
        if(auto d = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
        {
          t.stop();
          asked = true;
          f(*d);
        }
      });
      t.start(10);
      const auto p = listed(41);
      REQUIRE(!p->processes().isEmpty());
      CHECK(p->processes().front() == name);
      CHECK(p->accept());
      settle();
      CHECK(asked);
    };
    answer([](QFileDialog& d) { d.reject(); });
    CHECK(m.pads().empty());
    CHECK(e.commands() == n);

    answer([&](QFileDialog& d) {
      CHECK(d.nameFilters().join(' ').contains("*.wav"));
      d.selectFile(kick);
      static_cast<QDialog&>(d).done(QDialog::Accepted);
    });
    REQUIRE(m.pads().size() == 1);
    CHECK(m.pads()[0].note == 41);
    CHECK(e.commands() == n + 1);
    CHECK(sourceOf(m, m.pads()[0].id)->metadata().getName().contains("kick"));
    undo_all_and_back(doc, m, n);
  });
}

TEST_CASE("Note rack editor: a click is louder towards the bottom of a pad", "[noterack][ui][gui][gesture]")
{
  in_editor([](score::Document& doc, Model& m) {
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), doc.context());
    Editor e{doc, m};
    std::vector<int> played;
    QObject listener;
    QObject::connect(&m, &Model::playAsked, &listener, [&](int32_t, uint8_t v) {
      if(v > 0)
        played.push_back(v);
    });
    m.setLights(true, {});
    const auto r = e.view->rect({Part::Pad, 36, a});
    const auto x = e.pad(a).x();
    const int n = e.commands();
    for(double y : {r.top() + 1., r.center().y(), r.bottom() - 1.})
    {
      REQUIRE(e.view->hit({x, y}).part == Part::Pad);
      e.drag({{x, y}});
    }
    REQUIRE(played.size() == 3);
    CHECK(played[0] < 30);
    CHECK(played[0] >= 1);
    CHECK(played[1] == Approx(74).margin(2));
    CHECK(played[2] > 120);
    CHECK(played[2] <= 127);
    CHECK(e.commands() == n);
    m.setLights(false, {});
  });
}

TEST_CASE("Note rack editor: a pad says why it is silent", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 37, js_key, bell(0.5), dc);
    const auto none = addPad(m, -1, 38, dc);
    Editor e{doc, m};
    const auto over = [&](int32_t id) {
      QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverMove};
      ev.setPos(e.pad(id));
      e.view->scene()->sendEvent(e.view, &ev);
    };
    const auto says = [&](const char* text) { return e.view->toolTip().contains(text); };
    over(none);
    CHECK(says("nothing in it"));
    over(a);
    CHECK(says("score does not play"));
    // Followed under a mouse that does not move
    m.setLights(true, {});
    CHECK(!says("Silent"));
    const auto mute = [&](bool on) {
      auto p = *m.pad(a);
      p.mute = on;
      setPad(m, p, dc);
    };
    mute(true);
    CHECK(says("it is muted"));
    mute(false);
    CHECK(!says("Silent"));
    auto p = *m.pad(b);
    p.solo = true;
    setPad(m, p, dc);
    CHECK(says("another pad is in solo"));
    over(b);
    CHECK(!says("Silent"));
    m.setLights(false, {});
    CHECK(says("score does not play"));
  });
}

TEST_CASE("Note rack editor: the menu of the cuts stays open", "[noterack][ui][gui][gesture]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    std::vector<int32_t> pads;
    for(int note : {36, 37, 38, 39, 40})
      pads.push_back(addPad(m, -1, note, js_key, bell(0.5), dc));
    auto p = *m.pad(pads[1]);
    p.cuts = {pads[4]};
    setPad(m, p, dc);
    Editor e{doc, m};
    e.view->selectPad(pads[0]);
    const int n = e.commands();
    const auto before = m.pads();

    const QPointer menu = e.popup({Part::Cuts});
    const auto act = [&](const QString& text) {
      QAction* res{};
      for(auto act : menu->actions())
        if(act->text().startsWith(text))
          res = act;
      REQUIRE(res);
      return res;
    };
    const auto click = [&](const QString& text) {
      const QPointF at = menu->actionGeometry(act(text)).center();
      const QPointF global = menu->mapToGlobal(at);
      for(const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress,
                             QEvent::MouseButtonRelease})
      {
        QMouseEvent ev{
            type,
            at,
            global,
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
            {}};
        QApplication::sendEvent(menu, &ev);
      }
      settle();
      REQUIRE(menu);
      CHECK(menu->isVisible());
    };
    CHECK(!act("Cut each other")->isEnabled());
    click("C#2");
    click("D2");
    click("D#2");
    CHECK(act("C#2")->isChecked());
    click("D#2");
    CHECK(!act("D#2")->isChecked());
    CHECK(m.pad(pads[0])->cuts == std::vector{pads[1], pads[2]});
    CHECK(e.commands() == n + 4);

    click("Cut each other");
    CHECK(e.commands() == n + 5);
    CHECK(!act("Cut each other")->isEnabled());
    CHECK(m.pad(pads[0])->cuts == std::vector{pads[1], pads[2]});
    CHECK(m.pad(pads[1])->cuts == std::vector{pads[4], pads[2], pads[0]});
    CHECK(m.pad(pads[2])->cuts == std::vector{pads[1], pads[0]});
    CHECK(m.pad(pads[3])->cuts.empty());
    CHECK(m.pad(pads[4])->cuts.empty());

    click("No other pad");
    CHECK(!act("C#2")->isChecked());
    QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, {}};
    QApplication::sendEvent(menu, &escape);
    settle();
    CHECK((!menu || !menu->isVisible()));
    for(int i = e.commands(); i > n; i--)
      doc.commandStack().undoQuiet();
    CHECK(m.pads() == before);
  });
}

TEST_CASE("Note rack editor: a held pad ends with its view", "[noterack][ui][gui][gesture]")
{
  in_editor([](score::Document& doc, Model& m) {
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), doc.context());
    Editor e{doc, m};
    std::vector<std::pair<int32_t, int>> played;
    QObject listener;
    QObject::connect(&m, &Model::playAsked, &listener, [&](int32_t pad, uint8_t v) {
      played.emplace_back(pad, v);
    });
    m.setLights(true, {});
    e.mouse(QEvent::GraphicsSceneMousePress, e.pad(a));
    REQUIRE(played.size() == 1);
    CHECK(played[0].first == a);
    CHECK(played[0].second > 0);
    e.view->grabMouse();
    score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
        ->setDisplayedInterval(&score::test::base_interval(doc));
    settle();
    REQUIRE(played.size() == 2);
    CHECK(played[1] == std::pair{a, 0});
    m.setLights(false, {});
  });
}

TEST_CASE(
    "Note rack editor: a drag without its mouse or its view, and another edit",
    "[noterack][ui][gui][gesture]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 39, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->selectPad(a);
    const auto before = m.pads();
    const int index = stack.currentIndex();
    const auto press = [&] {
      const auto from = e.at({Part::PadVolume, 36, a});
      e.mouse(QEvent::GraphicsSceneMousePress, from);
      e.mouse(QEvent::GraphicsSceneMouseMove, from - QPointF{30., 0.});
      REQUIRE(m.pad(a)->volume < 1.f);
    };

    press();
    QEvent ungrab{QEvent::UngrabMouse};
    e.view->scene()->sendEvent(e.view, &ungrab);
    CHECK(m.pads() == before);
    CHECK(stack.currentIndex() == index);

    press();
    auto pad = *m.pad(b);
    pad.mute = true;
    setPad(m, pad, dc);
    CHECK(!e.view->inGesture());
    CHECK(stack.currentIndex() == index + 2);
    stack.undo();
    CHECK(m.pad(a)->volume < 1.f);
    CHECK(!m.pad(b)->mute);
    stack.undo();
    CHECK(m.pads() == before);

    press();
    e.view->grabMouse();
    score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
        ->setDisplayedInterval(&score::test::base_interval(doc));
    settle();
    CHECK(stack.currentIndex() == index + 1);
    CHECK(m.pad(a)->volume < 1.f);
    stack.undo();
    CHECK(m.pads() == before);
  });
}

TEST_CASE("Note rack editor: a pad pasted in another project keeps its sound", "[noterack][ui][gui][files]")
{
  using score::test::TwoProjects;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const TwoProjects projects;
    const auto key
        = UuidKey<Process::ProcessModel>::fromString(score::test::sound_process_uuid);
    auto& doc = *score::test::new_document(ctx);
    projects.move(doc, "a");
    auto& m = make_rack(doc);
    const auto pad = addPad(m, -1, 36, key, TwoProjects::sound, doc.context());
    REQUIRE(TwoProjects::files(m) == QStringList{TwoProjects::sound});
    {
      Editor e{doc, m};
      e.click({Part::Pad, 36, pad});
      REQUIRE(e.presenter->copy());
      REQUIRE(e.presenter->paste());
      CHECK(
          TwoProjects::files(m) == QStringList{TwoProjects::sound, TwoProjects::sound});
    }

    auto& elsewhere = *score::test::new_document(ctx);
    projects.move(elsewhere, "b");
    auto& other = make_rack(elsewhere);
    const auto there = addPad(other, -1, 40, elsewhere.context());
    Editor e{elsewhere, other};
    e.click({Part::Pad, 40, there});
    REQUIRE(e.presenter->paste());
    CHECK(TwoProjects::files(other) == QStringList{projects.file("a")});
  });
}

TEST_CASE("Note rack editor: a process is pasted in the graph that is shown", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, bell(0.5), dc);
    Editor e{doc, m};
    QMimeData mime;
    score::test::copy(
        mime, Selection{const_cast<Process::ProcessModel*>(sourceOf(m, a))}, dc);

    const auto nodes = [&](int32_t pad) {
      return m.graph(*m.pad(pad))->asHost()->childProcesses().size();
    };
    const auto first = nodes(a), second = nodes(b), all = m.nodes.size();
    e.click({Part::Pad, 38, b});
    settle();
    // As after a click beside the nodes
    dc.selectionStack.pushNewSelection({&m});
    REQUIRE(score::test::paste(mime, dc));
    CHECK(m.nodes.size() == all);
    CHECK(nodes(a) == first);
    CHECK(nodes(b) == second + 1);
    doc.commandStack().undo();
    CHECK(nodes(b) == second);
  });
}

TEST_CASE("Note rack editor: the place of the keyboard has the border of what is selected", "[noterack][ui][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    addPad(m, -1, 36, js_key, bell(0.5), doc.context());
    Editor e{doc, m};
    e.view->actions.newPad = [](std::optional<uint8_t>) {};
    const auto count = [&](int note, const QColor& c) {
      const auto img = e.picture(e.view->rect({Part::Pad, note}));
      int n = 0;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          n += img.pixel(x, y) == c.rgb();
      return n;
    };
    const auto& skin = score::Skin::instance();
    const auto blue = skin.Base2.main.brush.color();
    const auto r = e.view->rect({Part::Pad, 41});
    CHECK(count(41, blue) == 0);
    e.click({Part::Pad, 41});
    e.view->setFocus();
    const auto place = [&] { return e.picture(r.adjusted(8., 2., -8., -2.)); };
    const auto clicked = place();
    QKeyEvent right{QEvent::KeyPress, Qt::Key_Right, {}};
    e.view->scene()->sendEvent(e.view, &right);
    QKeyEvent left{QEvent::KeyPress, Qt::Key_Left, {}};
    e.view->scene()->sendEvent(e.view, &left);
    CHECK(count(41, blue) > r.width() + r.height());
    // Nothing more than that one
    CHECK(place() == clicked);
  });
}

TEST_CASE("Note rack editor: a click on a pad selects what it plays", "[noterack][ui][gui][selection]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, bell(0.5), dc);
    Editor e{doc, m};
    e.view->actions.newPad = [](std::optional<uint8_t>) {};
    const auto selected = [&](const QObject& o) {
      const auto s = dc.selectionStack.currentSelection();
      return s.size() == 1 && s.contains(dynamic_cast<const IdentifiedObjectAbstract*>(&o));
    };
    for(const auto id : {a, b})
    {
      e.click({Part::Pad, m.pad(id)->note, id});
      CHECK(selected(*m.graph(*m.pad(id))));
      CHECK(e.view->selectedPad() == id);
      e.click({Part::Name});
      CHECK(selected(*m.graph(*m.pad(id))));
    }
    // Nothing plays there
    e.click({Part::Pad, 41});
    CHECK(selected(m));

    // What is pasted goes in it
    QMimeData mime;
    score::test::copy(
        mime, Selection{const_cast<Process::ProcessModel*>(sourceOf(m, a))}, dc);
    const auto nodes = [&] {
      return m.graph(*m.pad(b))->asHost()->childProcesses().size();
    };
    const auto before = nodes();
    e.click({Part::Pad, 38, b});
    settle();
    REQUIRE(score::test::paste(mime, dc));
    CHECK(nodes() == before + 1);
    doc.commandStack().undo();

    // The keys are still for the pad
    e.click({Part::Pad, 36, a});
    CHECK(e.presenter->copy());
    CHECK(e.presenter->remove());
    CHECK_FALSE(m.pad(a));
    doc.commandStack().undo();
    CHECK(m.pad(a));
  });
}

TEST_CASE("Note rack editor: only the pad that is selected in the document has the blue border", "[noterack][ui][gui][selection]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 37, js_key, bell(0.5), dc);
    Editor e{doc, m};
    const auto& style = Process::GridStyle::instance();
    const auto blue = style.selection;
    const auto gray = Process::mix(style.background, style.light, 0.45);
    REQUIRE(blue.rgb() != gray.rgb());
    // One continuous pixel on all four sides, away from the rounded corners.
    const auto border = [&](int32_t id, const QColor& expected) {
      const auto img = e.picture(e.view->rect({Part::Pad, m.pad(id)->note, id}));
      const int w = img.width(), h = img.height();
      REQUIRE(w > 8);
      REQUIRE(h > 8);
      const auto marked = [&](QRgb c) { return c == blue.rgb() || c == gray.rgb(); };
      const auto matches = [&](QRgb edge, QRgb inside) {
        return (expected.isValid() ? edge == expected.rgb() : !marked(edge))
               && !marked(inside);
      };
      for(int x = 4; x < w - 4; ++x)
        if(!matches(img.pixel(x, 0), img.pixel(x, 1))
           || !matches(img.pixel(x, h - 1), img.pixel(x, h - 2)))
          return false;
      for(int y = 4; y < h - 4; ++y)
        if(!matches(img.pixel(0, y), img.pixel(1, y))
           || !matches(img.pixel(w - 1, y), img.pixel(w - 2, y)))
          return false;
      return true;
    };
    e.click({Part::Pad, 36, a});
    CHECK(dc.selectionStack.currentSelection().contains(m.graph(*m.pad(a))));
    CHECK(border(a, blue));
    CHECK(border(b, {}));

    // Something else, or nothing: the bar is about the pad all the same
    const auto other = GENERATE(false, true);
    dc.selectionStack.pushNewSelection(
        other ? Selection{m.graph(*m.pad(b))} : Selection{});
    settle();
    CHECK(e.view->selectedPad() == a);
    CHECK(border(a, gray));

    // By the keys
    e.view->setFocus();
    if(e.view->hasKeyboard())
    {
      QKeyEvent right{QEvent::KeyPress, Qt::Key_Right, {}};
      e.view->scene()->sendEvent(e.view, &right);
      CHECK(e.view->selectedPad() == b);
      CHECK(dc.selectionStack.currentSelection().contains(m.graph(*m.pad(b))));
      CHECK(border(b, blue));
      CHECK(border(a, {}));
    }
  });
}

TEST_CASE("Note rack: a pad and what it plays have one name", "[noterack][undo][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    auto& stack = doc.commandStack();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto b = addPad(m, -1, 38, js_key, bell(0.5), dc);
    const auto graph = [&](int32_t id) { return m.graph(*m.pad(id)); };
    const auto name = [&](int32_t id) { return graph(id)->metadata().getName(); };
    const auto source = [&](int32_t id) { return sourceOf(m, id); };
    const auto rename = [&](const Process::ProcessModel& p, const QString& to) {
      CommandDispatcher<>{dc.commandStack}.submit(
          new Scenario::Command::ChangeElementName<Process::ProcessModel>{p, to});
    };
    const auto seen = [&](int32_t id) { return Process::nameInHost(*graph(id)); };
    int told = 0;
    QString heard;
    QObject::connect(
        graph(a), &Process::ProcessModel::prettyNameChanged, graph(a), [&] {
      told++;
      heard = seen(a);
    });
    // Nobody named it: it is seen by what plays in it, and its address stays
    const auto first = m.padName(*m.pad(a));
    const auto plain = name(a), other = name(b);
    CHECK(seen(a) == first);
    rename(*source(a), "Bell");
    CHECK(m.padName(*m.pad(a)) == "Bell");
    CHECK(seen(a) == "Bell");
    CHECK(told > 0);
    CHECK(name(a) == plain);
    CHECK(m.pad(a)->name.isEmpty());

    // From the pad
    int steps = stack.currentIndex();
    auto pads = m.pads();
    pads[0].name = "Kick";
    CommandDispatcher<>{dc.commandStack}.submit(new EditPads{m, pads});
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(name(a) == "Kick");
    CHECK(graph(a)->metadata().touchedName());
    stack.undo();
    CHECK(name(a) == plain);
    CHECK(seen(a) == "Bell");
    CHECK_FALSE(graph(a)->metadata().touchedName());
    stack.redo();
    CHECK(name(a) == "Kick");

    // From the inspector
    steps = stack.currentIndex();
    rename(*graph(a), "Tom");
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(m.pad(a)->name == "Tom");
    CHECK(heard == "Tom");
    stack.undo();
    CHECK(m.pad(a)->name == "Kick");
    CHECK(name(a) == "Kick");
    CHECK(heard == "Kick");
    rename(*graph(b), "Snare");
    CHECK(m.pad(b)->name == "Snare");
    stack.undo();
    CHECK(m.pad(b)->name.isEmpty());
    CHECK(name(b) == other);
    CHECK(m.padName(*m.pad(b)) == first);
    stack.redo();
    CHECK(m.pad(b)->name == "Snare");

    // Saved, and as it was when each had its own
    const bool before = GENERATE(false, true);
    if(before)
    {
      const QSignalBlocker no_a{graph(a)->metadata()}, no_b{graph(b)->metadata()};
      graph(a)->metadata().restoreName("Nodal.7", false);
      auto& old = const_cast<Pad&>(*m.pad(b));
      old.name.clear();
    }
    else
    {
      // Two of one name: that of the second graph has a number, which is not seen
      auto two = m.pads();
      two[1].name = "Kick";
      CommandDispatcher<>{dc.commandStack}.submit(new EditPads{m, two});
      CHECK(seen(a) == "Kick");
      CHECK(seen(b) == "Kick");
      CHECK(m.pad(b)->name == "Kick");
      CHECK(name(b) != name(a));
      const auto copy = score::test::reload_via_json(dc.app, doc);
      REQUIRE(copy);
      const auto& n = *copy->findChildren<Model*>().front();
      CHECK(n.pads()[0].name == "Kick");
      CHECK(n.pads()[1].name == "Kick");
      stack.undo();
      CHECK(m.pad(b)->name == "Snare");
      CHECK(name(b) == "Snare");
    }
    for(const auto copy :
        {score::test::reload_via_bytes(dc.app, doc),
         score::test::reload_via_json(dc.app, doc)})
    {
      REQUIRE(copy);
      const auto rack = copy->findChildren<Model*>();
      REQUIRE(rack.size() == 1);
      const auto& n = *rack.front();
      REQUIRE(n.pads().size() == 2);
      CHECK(n.pads()[0].name == "Kick");
      CHECK(Process::nameInHost(*n.graph(n.pads()[0])) == "Kick");
      // What is addressed in a document stays where it is
      CHECK(n.graph(n.pads()[0])->metadata().getName() == (before ? "Nodal.7" : "Kick"));
      CHECK(n.pads()[1].name == "Snare");
      CHECK(n.graph(n.pads()[1])->metadata().getName() == "Snare");
    }
  });
}

TEST_CASE("Note rack: the cables of a pad stay when it is renamed", "[noterack][undo][gui]")
{
  in_editor([](score::Document& doc, Model& m) {
    auto& dc = doc.context();
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto source = sourceOf(m, a);
    REQUIRE(source);
    const auto cables = [&] {
      std::size_t n = 0;
      for(const auto* p : source->outlets())
        n += p->cables().size();
      for(const auto* p : source->inlets())
        n += p->cables().size();
      return n;
    };
    const auto before = cables();
    CHECK(before > 0);
    for(const auto text : {"Kick", "Tom"})
    {
      CommandDispatcher<>{dc.commandStack}.submit(
          new Scenario::Command::ChangeElementName<Process::ProcessModel>{
              *m.graph(*m.pad(a)), text});
      CHECK(cables() == before);
      CHECK(m.pad(a)->name == text);
    }
    const auto copy = score::test::reload_via_json(dc.app, doc);
    REQUIRE(copy);
    const auto& n = *copy->findChildren<Model*>().front();
    std::size_t loaded = 0;
    for(const auto* p : sourceOf(n, a)->outlets())
      loaded += p->cables().size();
    for(const auto* p : sourceOf(n, a)->inlets())
      loaded += p->cables().size();
    CHECK(loaded == before);
    doc.commandStack().undo();
    doc.commandStack().undo();
    CHECK(m.pad(a)->name.isEmpty());
    CHECK(cables() == before);
  });
}
