// The grid of a launcher, driven with the events of the mouse and the keyboard
// that a window gets: what is launched, and the one undo step of each edit.

#include <State/MessageListSerialization.hpp>

#include <Effect/EffectLayer.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Style/Level.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ApplicationPlugin.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/PortType.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>
#include <Process/State/MessageNode.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/Thumbnail.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Document/State/StateView.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/Outputs.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Inspector/Expression/ExpressionEditorWidget.hpp>
#include <Scenario/Inspector/Expression/ExpressionSection.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Inspector/Scene/SceneSettingsWidget.hpp>
#include <Scenario/Inspector/Scene/ScenesWidget.hpp>

#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Clips/ClipRow.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/LauncherPresenter.hpp>
#include <Clips/Launcher/LauncherView.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Clips/Track/TrackView.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Library/ProcessPicker.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Midi/MidiProcess.hpp>

#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/widgets/ValidationPalette.hpp>
#include <score/tools/GainScale.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <score/widgets/ApplicationStyle.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDrag>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSpinBox>
#include <QStatusTipEvent>
#include <QCheckBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QTemporaryDir>
#include <QUrl>
#include <QWidget>

#include <ossia/detail/algorithms.hpp>

#include <qpa/qwindowsysteminterface.h>
#include <ossia/detail/flicks.hpp>

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <Inspector/InspectorWidgetList.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/FormColumns.hpp>

#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Explorer.hpp>
#include <score_test/ExposedPaint.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Repaints.hpp>
#include <score_test/Signals.hpp>
#include <score_test/TwoProjects.hpp>

#include <algorithm>

using namespace Clips;
using Launcher::CellIndex;
using Launcher::Request;
using Launcher::Spot;

namespace
{
struct Layer
{
  Process::LayerView* view{};
  Process::LayerPresenter* presenter{};

  Layer(
      Process::ProcessModel& proc, const Process::Context& ctx, QGraphicsItem* parent,
      double y, double w, double h)
  {
    auto fact = ctx.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(proc);
    REQUIRE(fact);
    view = fact->makeLayerView(proc, ctx, parent);
    REQUIRE(view);
    view->setPos(0., y);
    presenter = fact->makeLayerPresenter(proc, view, ctx, nullptr);
    REQUIRE(presenter);
    presenter->setHeight(h);
    presenter->setWidth(w, w);
    presenter->on_zoomRatioChanged(TimeVal::fromMsecs(10.).impl);
  }
  ~Layer()
  {
    delete presenter;
    delete view;
  }
};

//! Four sounds which fade, loud enough to be seen
void write_beats(const QString& path)
{
  drwav_data_format fmt{};
  fmt.container = drwav_container_riff;
  fmt.format = DR_WAVE_FORMAT_IEEE_FLOAT;
  fmt.channels = 1;
  fmt.sampleRate = 48000;
  fmt.bitsPerSample = 32;
  std::vector<float> data(96000);
  for(std::size_t i = 0; i < data.size(); i++)
    data[i] = std::sin(i * 0.05) * std::exp(-double(i % 24000) / 5000.);
  drwav wav;
  REQUIRE(drwav_init_file_write(&wav, path.toStdString().c_str(), &fmt, nullptr));
  drwav_write_pcm_frames(&wav, data.size(), data.data());
  drwav_uninit(&wav);
}

using score::test::Repaints;

struct Fixture
{
  static constexpr double width = 900., height = 300.;
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  const Process::Context& pctx{
      score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
          ->context()};
  QGraphicsScene scene;
  QGraphicsView gv{&scene};
  QGraphicsRectItem root{QRectF{0., 0., width, 420.}};
  Launcher::Model& launcher;
  Track::Model& track;
  Layer grid;
  Layer below;
  Launcher::View& view;
  QTemporaryDir dir;
  std::vector<Request> asked;
  QObject listener;

  template <typename T>
  static T& add(score::Document& doc)
  {
    auto p = score::test::add_process(
        doc, score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl()), {});
    REQUIRE(p);
    return static_cast<T&>(*p);
  }

  static Launcher::Model& launcherInNodal(score::Document& doc)
  {
    auto nodal = score::test::add_process(
        doc, QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb"), {});
    REQUIRE(nodal);
    auto add = new Scenario::Command::AddChildProcess{
        *nodal, Metadata<ConcreteKey_k, Launcher::Model>::get(), {}, QPointF{}};
    CommandDispatcher<>{doc.context().commandStack}.submit(add);
    return static_cast<Launcher::Model&>(
        Process::asHost(nodal)->childProcesses().at(add->processId()));
  }

  explicit Fixture(score::Document& d, bool inNodal = false)
      : doc{d}
      , launcher{inNodal ? launcherInNodal(d) : add<Launcher::Model>(d)}
      , track{add<Track::Model>(d)}
      , grid{launcher, pctx, &root, 0., width, height}
      , below{track, pctx, &root, 310., width, 100.}
      , view{static_cast<Launcher::View&>(*grid.view)}
  {
    scene.addItem(&root);
    root.setPen(Qt::NoPen);
    scene.setSceneRect(0., 0., width, 420.);
    gv.setFrameShape(QFrame::NoFrame);
    gv.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    gv.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    gv.setAcceptDrops(true);
    gv.viewport()->setMouseTracking(true);
    gv.resize(int(width), 420);
    gv.show();
    gv.activateWindow();
    score::test::spin(50);
    QObject::connect(
        &launcher, &Launcher::Model::requested, &listener,
        [this](const Request& r) { asked.push_back(r); });
    // Nothing is played: what is asked is looked at.
    launcher.setExecuting(true);
  }
  ~Fixture()
  {
    launcher.setExecuting(false);
    scene.removeItem(&root);
  }

  QPointF center(Spot s, CellIndex i = {}) const { return view.rect(s, i).center(); }
  //! The part of a cell which is not a button
  QPointF cell(int lane, int row) const { return view.rect({lane, row}).center(); }

  void mouse(
      QEvent::Type t, QPointF pos, Qt::KeyboardModifiers mods = {},
      Qt::MouseButton b = Qt::LeftButton)
  {
    const QPointF at = gv.mapFromScene(view.mapToScene(pos));
    const bool held = t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick
                      || (t == QEvent::MouseMove && m_down);
    if(t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick)
      m_down = true;
    if(t == QEvent::MouseButtonRelease)
      m_down = false;
    QMouseEvent ev{
        t,    at, gv.viewport()->mapToGlobal(at), t == QEvent::MouseMove ? Qt::NoButton : b,
        held ? Qt::MouseButtons{b} : Qt::NoButton, mods};
    // What QApplication::keyboardModifiers() tells is what the last event of
    // the platform had.
    QApplication::sendEvent(gv.viewport(), &ev);
    QApplication::processEvents();
  }
  void click(QPointF pos, Qt::KeyboardModifiers mods = {})
  {
    mouse(QEvent::MouseButtonPress, pos, mods);
    mouse(QEvent::MouseButtonRelease, pos, mods);
  }
  void doubleClick(QPointF pos)
  {
    click(pos);
    mouse(QEvent::MouseButtonDblClick, pos);
    mouse(QEvent::MouseButtonRelease, pos);
  }
  void drag(QPointF from, QPointF to, Qt::KeyboardModifiers mods = {})
  {
    mouse(QEvent::MouseButtonPress, from, mods);
    mouse(QEvent::MouseMove, from + (to - from) / 3., mods);
    mouse(QEvent::MouseMove, (from + to) / 2., mods);
    mouse(QEvent::MouseMove, to, mods);
    mouse(QEvent::MouseButtonRelease, to, mods);
  }
  //! As the application does: shortcuts first.
  bool key(int k, Qt::KeyboardModifiers mods = {}, const QString& text = {})
  {
    QKeyEvent shortcut{QEvent::ShortcutOverride, k, mods, text};
    shortcut.ignore();
    QApplication::sendEvent(&gv, &shortcut);
    QKeyEvent press{QEvent::KeyPress, k, mods, text};
    QApplication::sendEvent(&gv, &press);
    QKeyEvent release{QEvent::KeyRelease, k, mods, text};
    QApplication::sendEvent(&gv, &release);
    QApplication::processEvents();
    return shortcut.isAccepted();
  }
  void type(const QString& t)
  {
    for(auto c : t)
      key(0, {}, c);
    key(Qt::Key_Return);
    score::test::spin(30);
  }

  LauncherClip& clip(int lane, int row, const QString& name, bool midi = false)
  {
    Id<LauncherClip> id;
    Scenario::Command::Macro m{new Command::EditLauncher, ctx};
    Launcher::Grid g{m, launcher};
    const auto [l, s] = g.cell({lane, row});
    id = g.edit.create(launcher, l, s, TimeVal::fromMsecs(2000.), [&](LauncherClip& c) {
      c.metadata().setName(name);
      if(!midi)
        return;
      Scenario::Command::AddOnlyProcessToInterval cmd{
          c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{}};
      auto& proc = static_cast<Midi::ProcessModel&>(cmd.redo(c.content(), ctx));
      for(int n = 0; n < 8; n++)
      {
        Midi::NoteData note;
        note.m_start = n / 8.;
        note.m_duration = 0.1;
        note.m_pitch = 50 + (n * 5) % 12;
        note.m_velocity = 100;
        proc.notes.add(new Midi::Note{Id<Midi::Note>{n + 1}, note, &proc});
      }
    });
    m.submit(new Command::AddClips{g.edit.finish()});
    m.commit();
    return launcher.clips.at(id);
  }
  CellIndex where(const LauncherClip& c) const { return Launcher::indexOf(launcher, c); }

  template <typename F, typename C>
  void step(const char* what, F&& gesture, C&& check)
  {
    INFO(what);
    const auto before = score::test::save_as_json(doc);
    const auto index = doc.commandStack().currentIndex();
    gesture();
    CHECK(doc.commandStack().currentIndex() == index + 1);
    check();
    while(doc.commandStack().currentIndex() > index)
      doc.commandStack().undo();
    CHECK((score::test::save_as_json(doc) == before));
  }

  QStringList menu(QPointF pos)
  {
    QMenu m;
    grid.presenter->fillContextMenu(
        m, {}, view.mapToScene(pos),
        pctx.app.applicationPlugin<Process::ApplicationPlugin>()
            .layerContextMenuRegistrar());
    QStringList res;
    for(auto a : m.actions())
      if(!a->text().isEmpty())
        res.push_back(a->text());
    return res;
  }

  QImage shot(const QString& name)
  {
    QApplication::processEvents();
    const double scale = 2.;
    QImage img{
        int(root.rect().width() * scale), int(root.rect().height() * scale),
        QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    {
      QPainter p{&img};
      scene.render(&p, QRectF{img.rect()}, root.rect());
    }
    if(const auto to = qEnvironmentVariable("SCORE_LAUNCHER_SHOTS"); !to.isEmpty())
    {
      QDir{}.mkpath(to);
      img.save(to + "/" + name + ".png");
    }
    return img;
  }

private:
  bool m_down{};
};

template <typename F>
void inFixture(F&& f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture fix{*doc};
    f(fix);
  });
}
}

TEST_CASE("Pressing in the grid launches and stops", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "kick");
    f.clip(1, 1, "bass");
    const auto index = f.doc.commandStack().currentIndex();

    f.click(f.center(Spot::LaunchClip, {0, 0}));
    REQUIRE(f.asked.size() == 2);
    CHECK(f.asked[0].kind == Request::Press);
    CHECK(f.asked[0].clip == a.id());
    CHECK(f.asked[1].kind == Request::Release);
    CHECK(f.asked[1].clip == a.id());
    f.asked.clear();

    // The square of an empty cell, and the ones below the lanes
    f.click(f.center(Spot::StopHere, {1, 0}));
    f.click(f.center(Spot::StopLane, {0, -1}));
    f.click(f.center(Spot::StopAll));
    REQUIRE(f.asked.size() == 3);
    CHECK(f.asked[0].kind == Request::StopLane);
    CHECK(f.asked[0].lane == f.launcher.lanes()[1].id);
    CHECK(f.asked[1].lane == f.launcher.lanes()[0].id);
    CHECK(f.asked[2].kind == Request::StopAll);
    f.asked.clear();

    // Selecting and dragging do not play.
    f.click(f.cell(0, 0));
    CHECK(f.asked.empty());
    CHECK(a.selection.get());

    // Return stops the score, here as elsewhere
    for(int row = 0; row < 2; row++)
    {
      CHECK_FALSE(f.key(Qt::Key_Return));
      CHECK_FALSE(f.key(Qt::Key_Return, Qt::ControlModifier));
      CHECK_FALSE(f.key(Qt::Key_Enter, Qt::KeypadModifier));
      CHECK(f.key(Qt::Key_Down));
    }
    CHECK(f.asked.empty());

    CHECK(f.doc.commandStack().currentIndex() == index);
  });
}

TEST_CASE("Gestures on the clips of a grid", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(0, 1, "b");
    f.clip(1, 0, "c");

    f.step("move", [&] { f.drag(f.cell(0, 0), f.cell(1, 1)); }, [&] {
      CHECK(f.where(a) == CellIndex{1, 1});
      CHECK(a.selection.get());
    });
    f.step("replace", [&] { f.drag(f.cell(0, 0), f.cell(1, 0)); }, [&] {
      CHECK(f.where(a) == CellIndex{1, 0});
      CHECK(f.launcher.clips.size() == 2);
    });
    f.step("in a new lane and a new scene", [&] {
      f.drag(f.cell(0, 0), f.cell(2, 2));
    }, [&] {
      CHECK(f.launcher.lanes().size() == 3);
      CHECK(f.launcher.rows().size() == 3);
      CHECK(f.where(a) == CellIndex{2, 2});
    });
    f.step("several", [&] {
      f.click(f.cell(0, 0));
      f.drag(f.cell(0, 0) - QPointF{0., 0.}, f.cell(0, 0));
      f.drag(
          f.view.rect({0, 2}).center(), f.view.rect(Spot::LaunchClip, {0, 0}).topLeft());
      CHECK(a.selection.get());
      CHECK(b.selection.get());
      f.drag(f.cell(0, 0), f.cell(0, 1));
    }, [&] {
      CHECK(f.where(a) == CellIndex{0, 1});
      CHECK(f.where(b) == CellIndex{0, 2});
    });
    const auto ctrl = [](bool held) {
      QWindowSystemInterface::handleKeyEvent(
          nullptr, held ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_Control,
          held ? Qt::ControlModifier : Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
    };
    f.click(f.cell(0, 0));
    ctrl(true);
    f.click(f.cell(0, 1));
    CHECK(a.selection.get());
    CHECK(b.selection.get());
    f.click(f.cell(0, 0));
    CHECK(!a.selection.get());
    CHECK(b.selection.get());
    f.click(f.cell(0, 0));
    ctrl(false);
    CHECK(a.selection.get());
    const auto dragHolding = [&](bool before, bool after, CellIndex from, CellIndex to) {
      const auto at = f.cell(from.lane, from.row), end = f.cell(to.lane, to.row);
      ctrl(before);
      f.mouse(QEvent::MouseButtonPress, at);
      f.mouse(QEvent::MouseMove, (at + end) / 2.);
      ctrl(after);
      f.mouse(QEvent::MouseMove, end);
      f.mouse(QEvent::MouseButtonRelease, end);
      ctrl(false);
    };
    f.step("copy with Ctrl", [&] { dragHolding(true, true, {0, 0}, {2, 0}); }, [&] {
      CHECK(f.launcher.clips.size() == 5);
      CHECK(f.where(a) == CellIndex{0, 0});
    });
    f.click(f.cell(0, 0));
    f.step("it is known when the drag starts", [&] {
      dragHolding(true, false, {0, 0}, {2, 0});
    }, [&] {
      CHECK(f.launcher.clips.size() == 4);
      CHECK(f.where(a) == CellIndex{0, 0});
    });
    f.click(f.cell(0, 0));
    f.step("and stays a move", [&] { dragHolding(false, true, {0, 0}, {2, 0}); }, [&] {
      CHECK(f.launcher.clips.size() == 3);
      CHECK(f.where(a) == CellIndex{2, 0});
    });
    f.click(f.cell(1, 0));
    f.step("only the one which is dragged when it is not selected", [&] {
      dragHolding(true, true, {0, 0}, {2, 0});
    }, [&] { CHECK(f.launcher.clips.size() == 4); });
    f.step("an empty clip", [&] { f.doubleClick(f.cell(1, 1)); }, [&] {
      CHECK(f.launcher.clips.size() == 4);
    });
    f.step("an empty clip out of the grid", [&] { f.doubleClick(f.cell(2, 3)); }, [&] {
      CHECK(f.launcher.lanes().size() == 3);
      CHECK(f.launcher.rows().size() == 4);
    });

    f.click(f.cell(0, 0));
    f.step("duplicate", [&] { CHECK(f.key(Qt::Key_D, Qt::ControlModifier)); }, [&] {
      CHECK(f.launcher.clips.size() == 4);
    });
    ctrl(false);
    f.click(f.cell(0, 0));
    f.step("remove", [&] { CHECK(f.grid.presenter->remove()); }, [&] {
      CHECK(f.launcher.clips.size() == 2);
    });
    f.click(f.cell(0, 0));
    REQUIRE(f.grid.presenter->copy());
    f.click(f.cell(1, 1));
    f.step("paste", [&] { CHECK(f.grid.presenter->paste()); }, [&] {
      const auto& lanes = f.launcher.lanes();
      const auto c = f.launcher.at(lanes[1].id, f.launcher.rows()[1].scene);
      REQUIRE(c);
      CHECK(c->metadata().getName() == "a");
    });
  });
}

TEST_CASE("Lanes and scenes are edited in place", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 1, "b");
    const auto lanes = f.launcher.lanes();
    const auto rows = f.launcher.rows();
    auto& stack = f.doc.commandStack();

    f.step("rename a lane", [&] {
      f.doubleClick(f.center(Spot::Lane, {0, -1}));
      f.type("Drums");
    }, [&] { CHECK(f.launcher.lanes()[0].name == "Drums"); });
    f.step("rename a scene", [&] {
      f.doubleClick(f.center(Spot::Scene, {-1, 1}));
      f.type("Verse");
    }, [&] { CHECK(f.launcher.rows()[1].name == "Verse"); });
    {
      const auto index = stack.currentIndex();
      f.doubleClick(f.center(Spot::Scene, {-1, 1}));
      f.key(0, {}, "x");
      f.key(Qt::Key_Escape);
      score::test::spin(30);
      CHECK(stack.currentIndex() == index);
      CHECK(f.asked.empty());
    }
    f.step("rename a clip", [&] {
      f.click(f.cell(0, 0));
      f.key(Qt::Key_F2);
      f.type("Kick");
    }, [&] { CHECK(f.launcher.clips.begin()->metadata().getName() == "Kick"); });
    f.step("move a lane", [&] {
      f.drag(f.center(Spot::Lane, {0, -1}), f.center(Spot::Lane, {1, -1}));
    }, [&] { CHECK(f.launcher.lanes()[1].id == lanes[0].id); });
    f.step("move a scene", [&] {
      f.drag(f.center(Spot::Scene, {-1, 1}), f.center(Spot::Scene, {-1, 0}));
    }, [&] { CHECK(f.launcher.rows()[0].scene == rows[1].scene); });
    // The keyboard goes with it
    for(const auto& [from, to] : {std::pair{1, 0}, std::pair{0, 1}})
    {
      CAPTURE(from, to);
      const auto index = stack.currentIndex();
      f.drag(f.center(Spot::Scene, {-1, from}), f.center(Spot::Scene, {-1, to}));
      f.key(Qt::Key_F2);
      f.type("Moved");
      CHECK(f.launcher.rows()[to].scene == rows[from].scene);
      CHECK(f.launcher.rows()[to].name == "Moved");
      CHECK(f.launcher.rows()[from].name != "Moved");
      while(stack.currentIndex() > index)
        stack.undo();
    }
    f.step("volume", [&] {
      const auto at = f.center(Spot::Volume, {1, -1});
      f.drag(at, at - QPointF{20., 0.});
    }, [&] { CHECK(f.launcher.lanes()[1].gain < 1.); });

    // Adding asks for a name.
    const auto before = stack.currentIndex();
    f.click(f.center(Spot::AddLane, {2, -1}));
    f.type("Pads");
    REQUIRE(f.launcher.lanes().size() == 3);
    CHECK(f.launcher.lanes()[2].name == "Pads");
    f.click(f.center(Spot::AddScene, {-1, 2}));
    f.type("Bridge");
    REQUIRE(f.launcher.rows().size() == 3);
    CHECK(f.launcher.rows()[2].name == "Bridge");
    CHECK(stack.currentIndex() == before + 2);
    stack.undo();
    CHECK(f.launcher.rows().size() == 2);
    stack.undo();
    CHECK(f.launcher.lanes().size() == 2);
    stack.redo();
    CHECK(f.launcher.lanes()[2].name == "Pads");
  });
}

TEST_CASE("What is added and named is one undo step", "[launcher][gui][undo]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    auto& stack = f.doc.commandStack();
    const bool lane = GENERATE(true, false);
    CAPTURE(lane);
    const auto index = stack.currentIndex();
    const auto add = [&] {
      f.click(lane ? f.center(Spot::AddLane, {1, -1}) : f.center(Spot::AddScene, {-1, 1}));
      score::test::spin(30);
    };
    const auto names = [&] {
      std::vector<QString> res;
      if(lane)
        for(const auto& l : f.launcher.lanes())
          res.push_back(l.name);
      else
        for(const auto& r : f.launcher.rows())
          res.push_back(r.name);
      return res;
    };
    const auto first = names();
    REQUIRE(first.size() == 1);

    SECTION("Escape keeps it with its name")
    {
      add();
      f.key(Qt::Key_Escape);
      score::test::spin(30);
      CHECK(names().size() == 2);
      CHECK(stack.currentIndex() == index + 1);
    }
    SECTION("Undone while the name is typed")
    {
      add();
      f.key(0, {}, "x");
      CHECK(stack.canUndo());
      stack.undo();
      CHECK(names() == first);
      f.key(Qt::Key_Return);
      score::test::spin(30);
      CHECK(names() == first);
      CHECK(stack.currentIndex() == index);
    }
    SECTION("Another edit meanwhile is after")
    {
      add();
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::ChangeElementName<Scenario::IntervalModel>{
              score::test::base_interval(f.doc), "other"});
      CHECK(stack.currentIndex() == index + 2);
      f.type("Late");
      CHECK(names().back() == "Late");
      CHECK(stack.currentIndex() == index + 3);
    }
    SECTION("Another one, with the mouse, ends the name")
    {
      add();
      f.key(0, {}, "A");
      f.click(lane ? f.center(Spot::AddLane, {2, -1}) : f.center(Spot::AddScene, {-1, 2}));
      score::test::spin(30);
      f.type("B");
      REQUIRE(names().size() == 3);
      CHECK(names()[1] == "A");
      CHECK(names()[2] == "B");
      CHECK(stack.currentIndex() == index + 2);
    }
    while(stack.currentIndex() > index)
      stack.undo();
    CHECK(names() == first);
  });
}

namespace
{
//! Makes `made` of the files that end in .zzclip
template <typename Made>
class HandlerOf final : public Process::ProcessDropHandler
{
  UuidKey<Process::ProcessModel> made = Metadata<ConcreteKey_k, Made>::get();

  ConcreteKey concreteKey() const noexcept override
  {
    return ConcreteKey{made.impl()};
  }
  QSet<QString> fileExtensions() const noexcept override { return {"zzclip"}; }
  UuidKey<Process::ProcessModel> processKey() const noexcept override { return made; }
  void dropPath(
      std::vector<ProcessDrop>& drops, const score::FilePath& path,
      const score::DocumentContext&) const noexcept override
  {
    ProcessDrop d;
    d.creation.key = made;
    d.creation.prettyName = path.basename;
    drops.push_back(std::move(d));
  }
};
}

TEST_CASE("Files that several processes take ask once what they become", "[launcher][clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& handlers = const_cast<Process::ProcessDropHandlerList&>(
        f.ctx.app.interfaces<Process::ProcessDropHandlerList>());
    handlers.insert(std::make_unique<HandlerOf<Midi::ProcessModel>>());
    handlers.insert(std::make_unique<HandlerOf<Media::Sound::ProcessModel>>());

    QList<QUrl> urls;
    for(const QString name : {"one.zzclip", "two.zzclip"})
    {
      QFile file{f.dir.filePath(name)};
      REQUIRE(file.open(QIODevice::WriteOnly));
      urls.push_back(QUrl::fromLocalFile(file.fileName()));
    }
    QMimeData files;
    files.setUrls(urls);

    const bool inTrack = GENERATE(false, true);
    const auto drop = [&] {
      const QPointF pos = inTrack ? f.below.view->mapToItem(&f.view, QPointF{100., 50.})
                                  : f.cell(0, 0);
      const QPoint at = f.gv.mapFromScene(f.view.mapToScene(pos));
      QDragEnterEvent enter{at, Qt::CopyAction, &files, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &enter);
      QDragMoveEvent move{at, Qt::CopyAction, &files, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &move);
      QDropEvent ev{at, Qt::CopyAction, &files, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &ev);
      QApplication::processEvents();
    };
    const auto made = [&] {
      std::vector<const Process::ProcessModel*> res;
      const auto add = [&](auto& clips) {
        for(auto& clip : clips)
          for(auto p : score::test::played_by(clip.content()))
            res.push_back(p);
      };
      add(f.launcher.clips);
      add(f.track.clips);
      return res;
    };

    score::test::MenuDriver menus;
    menus.answer = [](QMenu& m) { score::test::press_escape(m); };
    const auto index = f.doc.commandStack().currentIndex();
    drop();
    CHECK(menus.shown == 1);
    CHECK(made().empty());
    CHECK(f.launcher.clips.size() == 0);
    CHECK(f.track.clips.size() == 0);
    CHECK(f.doc.commandStack().currentIndex() == index);

    const auto midi = f.ctx.app.interfaces<Process::ProcessFactoryList>()
                          .get(Metadata<ConcreteKey_k, Midi::ProcessModel>::get())
                          ->prettyName();
    menus.answer = [&](QMenu& m) { score::test::click(m, midi); };
    f.step("drop", drop, [&] {
      const auto processes = made();
      REQUIRE(processes.size() == 2);
      for(auto p : processes)
        CHECK(qobject_cast<const Midi::ProcessModel*>(p));
    });
    CHECK(menus.shown == 2);
    CHECK(menus.title.contains("2"));
  });
}

TEST_CASE("The clip launched in the grid is selected", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(0, 1, "b");
    f.click(f.cell(0, 0));
    REQUIRE(a.selection.get());

    f.click(f.center(Spot::LaunchClip, {0, 1}));
    REQUIRE(f.asked.size() == 2);
    CHECK(f.asked[0].clip == b.id());
    CHECK(f.asked[1].kind == Request::Release);
    CHECK(b.selection.get());
    CHECK_FALSE(a.selection.get());

    // A launch by a pad or an address leaves the selection.
    launch(f.launcher, {.clip = a.id(), .kind = Request::Press});
    CHECK(b.selection.get());
    CHECK_FALSE(a.selection.get());
  });
}

TEST_CASE("The progress of a clip goes with its execution", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    auto& content = f.clip(0, 0, "a").content();
    int finished = 0;
    QObject::connect(
        &content, &Scenario::IntervalModel::executionEvent, &content,
        [&](Scenario::IntervalExecutionEvent e) {
      finished += e == Scenario::IntervalExecutionEvent::Finished;
    });
    content.duration.setPlayPercentage(0.5);
    f.launcher.resetExecution();
    CHECK(content.duration.playPercentage() == 0.);
    CHECK(finished == 1);
  });
}

TEST_CASE("The ways of launching a clip are explained", "[launcher][gui][help]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    const auto names = launchModes();

    struct Shown final : QObject
    {
      QString tip;
      bool eventFilter(QObject*, QEvent* e) override
      {
        if(e->type() == QEvent::StatusTip)
          tip = static_cast<QStatusTipEvent*>(e)->tip();
        return false;
      }
    } shown;
    QWidget window;
    window.installEventFilter(&shown);
    QMenu menu{&window};
    score::showHelpOfEntries(menu);
    f.grid.presenter->fillContextMenu(
        menu, {}, f.view.mapToScene(f.cell(0, 0)),
        f.pctx.app.applicationPlugin<Process::ApplicationPlugin>()
            .layerContextMenuRegistrar());
    for(int i = 0; i < names.size(); i++)
    {
      INFO(names[i].toStdString());
      const auto help = launchModeHelp(LaunchMode(i));
      CHECK(help.startsWith(names[i] + '\n'));
      const auto acts = menu.findChildren<QAction*>();
      const auto act = ossia::find_if(
          acts, [&](const QAction* act) { return act->text() == names[i]; });
      REQUIRE(act != acts.end());
      CHECK((*act)->statusTip() == help);
      CHECK((*act)->toolTip() == help);
      menu.hovered(*act);
      CHECK(shown.tip == help);
    }

    const QList<const IdentifiedObjectAbstract*> objs{&a};
    auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, objs, nullptr);
    REQUIRE(ws.size() == 1);
    const std::unique_ptr<QWidget> w{ws[0]};
    QComboBox* mode{};
    for(auto box : w->findChildren<QComboBox*>())
      if(box->findText(names[3]) == 3)
        mode = box;
    REQUIRE(mode);
    w->installEventFilter(&shown);
    for(int i = 0; i < names.size(); i++)
    {
      CHECK(mode->itemData(i, Qt::ToolTipRole).toString() == launchModeHelp(LaunchMode(i)));
      mode->highlighted(i);
      CHECK(shown.tip == launchModeHelp(LaunchMode(i)));
    }
  });
}

TEST_CASE("What is held is released when it cannot be anymore", "[launcher][gui][gesture]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    const auto released = [&] {
      REQUIRE(f.asked.size() == 2);
      CHECK(f.asked[0].kind == Request::Press);
      CHECK(f.asked[1].kind == Request::Release);
      CHECK(f.asked[1].clip == a.id());
    };
    SECTION("the keyboard goes elsewhere")
    {
      f.mouse(QEvent::MouseButtonPress, f.center(Spot::LaunchClip, {0, 0}));
      REQUIRE(f.asked.size() == 1);
      f.view.clearFocus();
      released();
      f.mouse(QEvent::MouseButtonRelease, f.center(Spot::LaunchClip, {0, 0}));
      released();
    }
    SECTION("the mouse is taken")
    {
      f.mouse(QEvent::MouseButtonPress, f.center(Spot::LaunchClip, {0, 0}));
      REQUIRE(f.asked.size() == 1);
      f.view.ungrabMouse();
      released();
      f.mouse(QEvent::MouseButtonRelease, f.center(Spot::LaunchClip, {0, 0}));
      released();
    }
    SECTION("a preset puts another clip in its place")
    {
      auto& b = f.clip(1, 0, "b");
      const auto idA = a.id(), idB = b.id();
      const auto preset
          = static_cast<const Process::ProcessModel&>(f.launcher).savePreset();
      const auto place = [&](const Id<LauncherClip>& id, int lane) {
        auto pl = f.launcher.clips.at(id).placement();
        pl.lane = f.launcher.lanes()[lane].id;
        return std::pair{id, pl};
      };
      EditBuilder edit{f.ctx};
      for(const auto& [id, pl] : {place(idA, 1), place(idB, 0)})
        edit.place(f.launcher.clips.at(id), pl);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Clips::Command::MoveClips{edit.finish()});
      QApplication::processEvents();

      f.mouse(QEvent::MouseButtonPress, f.center(Spot::LaunchClip, {0, 0}));
      REQUIRE(f.asked.size() == 1);
      CHECK(f.asked[0].clip == idB);
      REQUIRE(Process::loadPreset(f.launcher, preset, f.ctx));
      QApplication::processEvents();
      f.mouse(QEvent::MouseButtonRelease, f.center(Spot::LaunchClip, {0, 0}));
      REQUIRE(f.asked.size() == 2);
      CHECK(f.asked[1].kind == Request::Release);
      CHECK(f.asked[1].clip == idA);
    }
  });
}

TEST_CASE("The menu of the grid waits for the focus asked by the click", "[launcher][gui][menus]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    int asked = 0;
    QObject::connect(
        &f.view, &Process::LayerView::askContextMenu, &f.view, [&] { asked++; });
    QGraphicsSceneContextMenuEvent ev{QEvent::GraphicsSceneContextMenu};
    ev.setPos(f.view.rect({0, 0}).center());
    ev.setScenePos(f.view.mapToScene(ev.pos()));
    f.view.scene()->sendEvent(&f.view, &ev);
    CHECK(asked == 0);
    QApplication::processEvents();
    CHECK(asked == 1);
  });
}

TEST_CASE("Nothing else is edited during a gesture of the grid", "[launcher][gui][gesture]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 1, "b");
    f.click(f.cell(0, 0));
    REQUIRE(f.grid.presenter->copy());
    auto& stack = f.doc.commandStack();
    const auto drag = [&](auto&& act) {
      f.mouse(QEvent::MouseButtonPress, f.cell(0, 0));
      f.mouse(QEvent::MouseMove, f.cell(0, 1));
      CHECK_FALSE(f.view.ghosts().empty());
      act();
      f.mouse(QEvent::MouseMove, f.cell(0, 1));
      f.mouse(QEvent::MouseButtonRelease, f.cell(0, 1));
    };

    const std::vector<std::pair<const char*, std::function<void()>>> actions{
        {"duplicate",
         [&] {
           f.key(Qt::Key_D, Qt::ControlModifier);
           // Ctrl is up again: held, the drag copies.
           f.key(Qt::Key_F12);
         }},
        {"rename", [&] { f.key(Qt::Key_F2); }},
        {"the arrows", [&] { f.key(Qt::Key_Right); }},
        {"cut", [&] { CHECK(f.grid.presenter->cut()); }},
        {"paste", [&] { CHECK(f.grid.presenter->paste()); }},
        {"remove", [&] { CHECK(f.grid.presenter->remove()); }},
        {"select all", [&] { CHECK(f.grid.presenter->selectAll()); }}};
    for(const auto& [name, act] : actions)
      f.step(name, [&] { drag(act); }, [&] {
        CHECK(f.launcher.clips.size() == 2);
        CHECK(f.where(a) == CellIndex{0, 1});
        CHECK(f.where(b) == CellIndex{1, 1});
        CHECK(f.asked.empty());
      });

    // An undo, and anything else that changes the document, ends the gesture.
    const auto index = stack.currentIndex();
    drag([&] { stack.undo(); });
    CHECK(stack.currentIndex() == index - 1);
    CHECK(f.view.ghosts().empty());
    stack.redo();
    CHECK(f.launcher.clips.size() == 2);
    drag([&] { f.view.ungrabMouse(); });
    CHECK(stack.currentIndex() == index);
  });
}

TEST_CASE("What a drag of a volume causes is a part of it", "[launcher][gui][gesture]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 0, "b");
    REQUIRE(f.launcher.lanes().size() >= 2);
    const auto bar = f.view.rect(Spot::Volume, {0, -1});
    const auto at = [&](double dx) { return bar.center() + QPointF{dx, 0.}; };
    const auto gain = [&](int i) { return f.launcher.lanes()[i].gain; };

    // The second lane is at half of the first
    const auto follow = QObject::connect(
        &f.launcher, &Launcher::Model::clipsChanged, &f.launcher, [&] {
      auto lanes = f.launcher.lanes();
      if(lanes[1].gain == lanes[0].gain / 2.)
        return;
      lanes[1].gain = lanes[0].gain / 2.;
      EditBuilder edit{f.ctx};
      edit.setLanes(f.launcher, std::move(lanes));
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::EditLanes{edit.finish()});
    });
    double seen{};
    f.step("dragging", [&] {
      f.mouse(QEvent::MouseButtonPress, at(0.));
      f.mouse(QEvent::MouseMove, at(-20.));
      f.mouse(QEvent::MouseMove, at(-30.));
      f.mouse(QEvent::MouseButtonRelease, at(-30.));
    }, [&] {
      seen = gain(0);
      CHECK(seen < 1.);
      CHECK(gain(1) == seen / 2.);
      f.doc.commandStack().undo();
      CHECK(gain(0) == 1.);
      f.doc.commandStack().redo();
      CHECK(gain(0) == seen);
      CHECK(gain(1) == seen / 2.);
    });
    QObject::disconnect(follow);
  });
}

TEST_CASE("The volume of a lane is heard while it is dragged", "[launcher][gui][gesture]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    auto& stack = f.doc.commandStack();
    const auto gain = [&] { return f.launcher.lanes()[0].gain; };
    const auto bar = f.view.rect(Spot::Volume, {0, -1});
    const auto at = [&](double dx) { return bar.center() + QPointF{dx, 0.}; };
    const auto db = [&] { return ossia::detail::LinearGainToDecibels(gain()); };
    // The pixels before the drag starts do not count
    const auto after = [&](double dx) {
      return (dx + std::copysign(Process::LevelDrag::threshold, -dx))
             * -score::GainScale::silence_db
             / std::max(bar.width(), Process::LevelDrag::min_travel);
    };

    f.step("dragging", [&] {
      const auto index = stack.currentIndex();
      f.mouse(QEvent::MouseButtonPress, at(0.));
      f.mouse(QEvent::MouseMove, at(-20.));
      CHECK(std::abs(db() - after(-20.)) < 0.6);
      f.mouse(QEvent::MouseMove, at(-30.));
      CHECK(std::abs(db() - after(-30.)) < 0.6);
      CHECK(stack.currentIndex() == index);
      f.mouse(QEvent::MouseButtonRelease, at(-30.));
    }, [&] { CHECK(std::abs(db() - after(-30.)) < 0.6); });
    CHECK(gain() == 1.);

    // Pressed anywhere, and dragged past the end
    const auto index = stack.currentIndex();
    f.click({bar.left() + 4., bar.center().y()});
    f.drag(at(0.), at(25.));
    f.drag(at(0.), at(0.));
    CHECK(gain() == 1.);
    CHECK(stack.currentIndex() == index);

    f.mouse(QEvent::MouseButtonPress, at(0.));
    f.mouse(QEvent::MouseMove, at(-20.));
    CHECK(gain() < 1.);
    f.key(Qt::Key_Escape);
    CHECK(gain() == 1.);
    f.mouse(QEvent::MouseButtonRelease, at(-20.));
    CHECK(gain() == 1.);

    f.mouse(QEvent::MouseButtonPress, at(0.));
    f.mouse(QEvent::MouseMove, at(-20.));
    stack.undo();
    CHECK(gain() == 1.);
    f.mouse(QEvent::MouseMove, at(-30.));
    f.mouse(QEvent::MouseButtonRelease, at(-30.));
    CHECK(gain() == 1.);

    f.drag(at(0.), at(-20.));
    const double dragged = gain();
    REQUIRE(dragged < 1.);
    f.step("reset", [&] { f.doubleClick(at(-10.)); }, [&] { CHECK(gain() == 1.); });
    CHECK(gain() == dragged);

    const auto type = [&](const QString& text) {
      QMenu m;
      f.grid.presenter->fillContextMenu(
          m, {}, f.view.mapToScene(at(0.)),
          f.pctx.app.applicationPlugin<Process::ApplicationPlugin>()
              .layerContextMenuRegistrar());
      REQUIRE(!m.actions().empty());
      CHECK(m.actions()[0]->text() == "Type a value...");
      m.actions()[0]->trigger();
      f.type(text);
    };
    f.step("typed", [&] { type("-6"); }, [&] { CHECK(std::abs(db() + 6.) < 1e-6); });
    f.step("typed too loud", [&] { type("12"); }, [&] { CHECK(gain() == 1.); });
  });
}

TEST_CASE("Clips selected after other objects have their fields", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(0, 1, "b");
    const auto& root = *Scenario::closestParentInterval(&f.launcher);
    const auto& start = Scenario::startTimeSync(
        root, dynamic_cast<const Scenario::ScenarioInterface&>(*root.parent()));
    auto& list = f.ctx.app.interfaces<Inspector::InspectorWidgetList>();
    const auto widgets = list.make(f.ctx, {&root, &start}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> summary{widgets[0]};
    // It goes on with objects of a scenario, not with clips
    CHECK(list.update(summary.get(), {&start, &root}));
    CHECK_FALSE(list.update(summary.get(), {&a, &b}));

    const auto clips = list.make(f.ctx, {&a, &b}, nullptr);
    REQUIRE(clips.size() == 1);
    const std::unique_ptr<QWidget> w{clips[0]};
    CHECK(!w->findChildren<score::TimeSpinBox*>().empty());
  });
}

TEST_CASE("A scene that is selected has an inspector of its own", "[launcher][gui][inspector][scenes]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(1, 0, "a");
    f.clip(0, 0, "b");
    f.clip(0, 2, "c");
    auto& stack = f.ctx.selectionStack;
    int told = 0;
    QObject::connect(
        &stack, &score::SelectionStack::currentSelectionChanged, &f.view,
        [&] { told++; });
    const auto made = [&] {
      QList<const IdentifiedObjectAbstract*> objects;
      for(const auto& obj : stack.currentSelection())
        objects.push_back(obj);
      REQUIRE(!objects.empty());
      const auto widgets
          = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
              f.ctx, objects, nullptr);
      REQUIRE(widgets.size() == 1);
      return std::unique_ptr<QWidget>{widgets[0]};
    };
    const auto& interval = *f.launcher.scenesInterval();
    const auto sceneName = [&](int i) { return interval.scenes()->scenes[i].name; };
    REQUIRE(interval.scenes()->scenes.size() >= 3);

    for(const int row : {1, 0, 2})
    {
      CAPTURE(row);
      told = 0;
      f.click(f.center(Spot::Scene, {-1, row}));
      score::test::spin(20);
      CHECK(told > 0);
      const auto w = made();
      CHECK(w->objectName() == "SceneInspector");
      const auto name = w->findChild<QLineEdit*>("SceneName");
      REQUIRE(name);
      CHECK(name->text() == sceneName(row));
      CHECK(w->findChild<QWidget*>("SceneMessages"));
      CHECK(w->findChild<QWidget*>("SceneTrigger"));
      CHECK_FALSE(w->findChild<QWidget*>("SceneSettings"));
      CHECK(w->findChild<QWidget*>("SceneList")->isHidden());
      CHECK_FALSE(w->findChild<QWidget*>("LaneName"));
      CHECK_FALSE(w->findChild<QWidget*>("FirstNote"));

      const auto before = sceneName(row);
      name->setText("Bridge");
      name->editingFinished();
      CHECK(sceneName(row) == "Bridge");
      f.doc.commandStack().undo();
      CHECK(sceneName(row) == before);
      CHECK(name->text() == before);
    }

    // A clip of it, then the launcher
    score::SelectionDispatcher{stack}.select(clip);
    CHECK(made()->objectName() != "SceneInspector");
    f.click(f.center(Spot::Scene, {-1, 1}));
    CHECK(made()->objectName() == "SceneInspector");
    f.click(f.view.rect({0, -1}).topLeft() + QPointF{40., 8.});
    const auto w = made();
    CHECK(w->objectName() != "SceneInspector");
    CHECK(w->findChild<QWidget*>("FirstNote"));
  });
}

TEST_CASE("The inspector of a clip that is gone does not follow the scenes", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(0, 0, "a");
    auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&c.content()}, nullptr);
    REQUIRE(ws.size() == 1);
    const std::unique_ptr<QWidget> w{ws[0]};
#if defined(__GLIBC__)
    // What is freed is overwritten
    mallopt(M_PERTURB, 0xA5);
#endif
    // As the panel does, it stays until the event loop goes on
    f.doc.commandStack().undo();
    REQUIRE(f.launcher.clips.empty());
    Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
    addScene(m, f.launcher, 0, "other");
    m.commit();
#if defined(__GLIBC__)
    mallopt(M_PERTURB, 0);
#endif
  });
}

TEST_CASE("The inspectors of a launcher have one column of fields", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(0, 0, "Kick");
    f.clip(1, 0, "Bass");
    const auto widget = [&](const IdentifiedObjectAbstract& o) {
      auto ws
          = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(f.ctx, {&o}, nullptr);
      REQUIRE(ws.size() == 1);
      std::unique_ptr<QWidget> w{ws[0]};
      w->resize(300, 900);
      w->show();
      score::test::spin(50);
      return w;
    };
    const auto check = [](QWidget& w, const QStringList& names) {
      std::vector<int> rows;
      std::optional<int> x;
      for(auto label : w.findChildren<QLabel*>())
        if(label->isVisible() && names.contains(label->text()))
        {
          INFO(label->text().toStdString());
          // The editor of a trigger is under its name, on all of the width
          if(auto field = label->buddy())
          {
            const int left = field->mapTo(&w, QPoint{}).x();
            CHECK(left == x.value_or(left));
            x = left;
          }
          rows.push_back(label->mapTo(&w, label->rect().center()).y());
        }
      CHECK(std::ssize(rows) >= names.size());
      for(auto label : w.findChildren<Inspector::RowLabel*>())
        if(label->isVisible())
        {
          INFO(label->text().toStdString());
          CHECK_FALSE(label->isElided());
        }
      std::ranges::sort(rows);
      for(std::size_t i = 1; i < rows.size(); i++)
        CHECK(rows[i] - rows[i - 1] >= 20);
    };
    const auto lanes = widget(f.launcher);
    check(
        *lanes, {"Start on", "Tolerance", "First note", "Lane 1", "Volume",
                 "Ignore scenes", "Lane 2"});

    // Nothing is wrong with an inlet without any address
    int addresses = 0;
    for(auto edit : lanes->findChildren<QLineEdit*>())
      if(const auto v = edit->property("score_input_validity"); v.isValid())
      {
        addresses++;
        CHECK(v.toInt() == int(score::InputValidity::Valid));
        edit->setText("not an address");
        CHECK(edit->property("score_input_validity").toInt()
              == int(score::InputValidity::Invalid));
        edit->setText({});
        CHECK(edit->property("score_input_validity").toInt()
              == int(score::InputValidity::Valid));
      }
    CHECK(addresses > 0);

    const auto clip = widget(c);
    CHECK(widget(c.content())->findChild<QWidget*>("Launch"));
    check(
        *clip, {"When pressed", "Quantization", "Tolerance", "Legato", "Trigger",
                "Follow action", "Length", "Content start", "Audio Out", "At the end"});
  });
}

TEST_CASE("A slider is drawn between its two values", "[gui][paint]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    const auto& style = Process::GridStyle::instance();
    const auto drawn = [&](double from, double to) {
      QImage img{100, 4, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::transparent);
      {
        QPainter p{&img};
        style.slider(p, img.rect(), from, to);
      }
      std::pair<int, int> res{-1, -1};
      for(int x = 0; x < img.width(); x++)
        if(img.pixelColor(x, 2) == style.accent)
        {
          if(res.first < 0)
            res.first = x;
          res.second = x + 1;
        }
      return res;
    };
    CHECK(drawn(0., 0.5) == std::pair{0, 50});
    CHECK(drawn(0.5, 0.25) == std::pair{25, 50});
    CHECK(drawn(0.25, 0.75) == std::pair{25, 75});
    CHECK(drawn(-1., 2.) == std::pair{0, 100});
  });
}

TEST_CASE("The help of the grid follows what it is about", "[launcher][gui][help]")
{
  inFixture([](Fixture& f) {
    f.launcher.setExecuting(false);
    f.clip(0, 0, "a");
    f.launcher.setRecording(true);
    f.mouse(QEvent::MouseMove, f.center(Spot::Record));
    const auto records = f.view.toolTip();
    CHECK_FALSE(records.isEmpty());
    f.launcher.setRecording(false);
    CHECK(f.view.toolTip() != records);

    f.mouse(QEvent::MouseMove, f.center(Spot::Volume, {0, -1}));
    CHECK(f.view.toolTip().contains(" 0.0 dB"));
    {
      EditBuilder e{f.ctx};
      Launcher::changeLane(
          e, f.launcher, f.launcher.lanes()[0].id, [](Lane& l) { l.gain = 0.25; });
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
    }
    CHECK(f.view.toolTip().contains("-12.0 dB"));

    // What is under the mouse goes.
    f.mouse(QEvent::MouseMove, f.cell(0, 0));
    CHECK(f.view.toolTip() == "a");
    f.grid.presenter->selectAll();
    QApplication::processEvents();
    f.grid.presenter->remove();
    CHECK(f.view.toolTip().isEmpty());

    // What there is, not what can be done with it
    f.mouse(QEvent::MouseMove, f.center(Spot::Lane, {0, -1}));
    CHECK(f.view.toolTip() == Clips::Launcher::laneName(f.launcher.lanes(), f.launcher.lanes()[0]));
    f.mouse(QEvent::MouseMove, f.center(Spot::Quantization));
    CHECK(f.view.toolTip() == "Quantization");
  });
}

namespace
{
QAction* writes(QMenu& menu, const Fixture& f)
{
  f.grid.presenter->fillContextMenu(
      menu, {}, f.view.mapToScene(f.center(Spot::StopAll)),
      f.pctx.app.applicationPlugin<Process::ApplicationPlugin>()
          .layerContextMenuRegistrar());
  const auto actions = menu.actions();
  const auto it = ossia::find_if(
      actions, [](const QAction* a) { return a->text() == "Write to tracks"; });
  REQUIRE(it != actions.end());
  return *it;
}
}

TEST_CASE("What is launched is written to tracks from the menu", "[launcher][gui][menu]")
{
  inFixture([](Fixture& f) {
    f.launcher.setExecuting(false);
    CHECK(f.view.rect(Spot::Record).isEmpty());
    {
      QMenu menu;
      auto act = writes(menu, f);
      CHECK(act->isEnabled());
      CHECK(act->icon().isNull());
      CHECK_FALSE(act->isChecked());
      act->trigger();
      CHECK(f.launcher.recording());
    }
    CHECK_FALSE(f.view.rect(Spot::Record).isEmpty());
    {
      QMenu menu;
      auto act = writes(menu, f);
      CHECK(act->isChecked());
      act->trigger();
      CHECK_FALSE(f.launcher.recording());
    }
    f.launcher.setRecording(true);
    f.click(f.center(Spot::Record));
    CHECK_FALSE(f.launcher.recording());
  });
}

TEST_CASE("A launcher in a Nodal says why it does not record", "[launcher][gui][help]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc, true};
    QMenu menu;
    const auto act = writes(menu, f);
    CHECK_FALSE(act->isEnabled());
    CHECK(act->statusTip().contains("interval"));
  });
}

TEST_CASE("Nothing is painted again while what is launched is recorded", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.launcher.setExecuting(false);
    f.clip(0, 0, "a");
    f.launcher.setRecording(true);
    score::test::spin(50);
    Repaints r{*f.gv.viewport()};
    score::test::spin(600);
    CHECK(r.area() == 0.);
  });
}

TEST_CASE("The other buttons do not open nor make clips", "[launcher][gui][gesture]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    const auto button = GENERATE(Qt::MiddleButton, Qt::RightButton);
    f.mouse(QEvent::MouseButtonDblClick, f.cell(0, 1), {}, button);
    f.mouse(QEvent::MouseButtonRelease, f.cell(0, 1), {}, button);
    CHECK(f.launcher.clips.size() == 1);
  });
}

TEST_CASE("The fields of a lane that moves go with it", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    for(int i = 0; i < 4; i++)
      f.clip(i, 0, "clip");
    auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.launcher}, nullptr);
    REQUIRE(ws.size() == 1);
    const std::unique_ptr<QWidget> w{ws[0]};
    w->resize(300, 1500);
    w->show();
    score::test::spin(50);
    const auto lanes = [&] { return f.launcher.lanes(); };
    const auto change = [&](auto f2) {
      EditBuilder e{f.ctx};
      f2(e);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
      score::test::spin(50);
    };
    change([&](auto& e) {
      changeLane(e, f.launcher, lanes()[2].id, [](Lane& l) { l.name = "Bass"; });
    });
    // From top to bottom
    const auto names = [&] {
      auto res = w->findChildren<QLineEdit*>("LaneName");
      std::ranges::sort(res, {}, [&](auto edit) {
        return edit->mapTo(w.get(), QPoint{}).y();
      });
      return res;
    };
    const auto before = names();
    REQUIRE(before.size() == 4);
    REQUIRE(before[2]->text() == "Bass");

    change([&](auto& e) { moveLane(e, f.launcher, lanes()[2].id, 0); });
    const auto after = names();
    REQUIRE(after.size() == 4);
    CHECK(after[0] == before[2]);
    CHECK(after[1] == before[0]);
    CHECK(after[2] == before[1]);
    CHECK(after[3] == before[3]);
    // The place of each one is the new one
    for(int i = 0; i < 4; i++)
    {
      const auto place = "Lane " + QString::number(i + 1);
      CHECK(after[i]->placeholderText() == place);
      CHECK(ossia::any_of(w->findChildren<Inspector::RowLabel*>(), [&](auto l) {
        return l->text() == place && l->buddy() == after[i];
      }));
    }

    change([&](auto& e) { removeLane(e, f.launcher, lanes()[1].id); });
    CHECK(names().size() == 3);
    f.doc.commandStack().undo();
    score::test::spin(50);
    CHECK(names().size() == 4);
    f.doc.commandStack().undo();
    score::test::spin(50);
    CHECK(names()[2]->text() == "Bass");
  });
}

TEST_CASE("The fields of the lanes stay while they are edited", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 0, "b");
    const auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.launcher}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> w{widgets[0]};
    const auto gains = [&] {
      QList<QDoubleSpinBox*> res;
      for(auto box : w->findChildren<QDoubleSpinBox*>())
        if(box->maximum() == 0.)
          res.push_back(box);
      return res;
    };
    REQUIRE(gains().size() == 2);
    const QPointer<QDoubleSpinBox> gain = gains()[0];
    CHECK(gain->text() == "0.0 dB");
    gain->stepUp();
    CHECK(f.launcher.lanes()[0].gain == 1.);
    // One edit for the notches of a wheel
    const auto index = f.doc.commandStack().currentIndex();
    for(int i = 0; i < 5; i++)
    {
      gain->stepDown();
      score::test::spin(20);
      REQUIRE(gain);
    }
    const auto quieter = std::pow(10., -5. / 20.);
    CHECK(score::test::wait_until(
        [&] { return std::abs(f.launcher.lanes()[0].gain - quieter) < 0.0001; }));
    CHECK(f.doc.commandStack().currentIndex() == index + 1);

    // Nor is it lost with the field
    w->show();
    gain->stepDown();
    w->hide();
    score::test::spin(20);
    CHECK(f.launcher.lanes()[0].gain < quieter - 0.01);
    f.doc.commandStack().undo();
    CHECK(f.doc.commandStack().currentIndex() == index + 1);

    // An undo, a redo or a save does not wait for the wheel to stop
    {
      w->show();
      score::test::spin(20);
      auto& stack = f.doc.commandStack();
      const auto is = [&](double db) {
        return std::abs(f.launcher.lanes()[0].gain - std::pow(10., db / 20.)) < 0.0001;
      };
      gain->stepDown();
      stack.undo();
      CHECK(is(-5.));
      CHECK(stack.currentIndex() == index + 1);
      REQUIRE(stack.canRedo());
      stack.redo();
      CHECK(is(-6.));
      stack.undo();
      score::test::spin(20);

      gain->stepUp();
      CHECK_FALSE(stack.canRedo());
      CHECK_FALSE(stack.isAtSavedIndex());
      stack.redo();
      CHECK(is(-4.));
      CHECK(stack.currentIndex() == index + 2);
      stack.undo();
      score::test::spin(20);

      gain->stepDown();
      stack.markCurrentIndexAsSaved();
      CHECK(is(-6.));
      CHECK(stack.isAtSavedIndex());
      score::test::spin(300);
      CHECK(stack.isAtSavedIndex());
      stack.undo();
      score::test::spin(20);
      CHECK(is(-5.));

      const auto taken = [&](QKeySequence::StandardKey keys) {
        const auto key = QKeySequence::keyBindings(keys).front()[0];
        QKeyEvent e{QEvent::ShortcutOverride, key.key(), key.keyboardModifiers()};
        QApplication::sendEvent(gain, &e);
        return e.isAccepted();
      };
      gain->stepDown();
      CHECK_FALSE(taken(QKeySequence::Undo));
      CHECK_FALSE(taken(QKeySequence::Redo));
      stack.undo();
      score::test::spin(20);
      CHECK(gain->text() == "-5.0 dB");
      CHECK_FALSE(taken(QKeySequence::Undo));
      gain->findChild<QLineEdit*>()->insert("1");
      CHECK(taken(QKeySequence::Undo));
      gain->findChild<QLineEdit*>()->undo();
      gain->interpretText();
      gain->editingFinished();
      score::test::spin(20);
      CHECK(is(-5.));
      CHECK(stack.currentIndex() == index + 1);
      w->hide();
    }

    // What is typed in a field stays when another one changes.
    const auto name = w->findChildren<QLineEdit*>("LaneName")[1];
    name->setText("Bass");
    gain->stepDown();
    gain->editingFinished();
    score::test::spin(20);
    CHECK(name->text() == "Bass");

    f.doc.commandStack().undo();
    score::test::spin(20);
    CHECK(gain->text() == "-5.0 dB");
    const auto typed = [&](const char* text) {
      gain->findChild<QLineEdit*>()->setText(text);
      gain->interpretText();
      gain->editingFinished();
      score::test::spin(20);
      return f.launcher.lanes()[0].gain;
    };
    CHECK(std::abs(typed("-1,5") - std::pow(10., -1.5 / 20.)) < 0.0001);
    CHECK(typed("12 dB") == 1.);
    CHECK(gain->text() == "0.0 dB");
    CHECK(typed("-inf") == 0.);
    CHECK(gain->text() == "-inf dB");
    f.clip(2, 0, "c");
    score::test::spin(20);
    CHECK(gains().size() == 3);
  });
}

TEST_CASE("A saved layer keeps its length", "[launcher][clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(0, 0, "a", true);
    const auto& proc = *score::test::played_by(clip.content()).front();
    JSONReader r;
    r.stream.StartObject();
    Process::copyProcess(r, proc);
    r.obj["Path"] = score::IDocument::path(proc);
    r.obj["Duration"] = 3000.;
    r.stream.EndObject();
    auto json = readJson(r.toByteArray());
    // As the library writes it
    json.RemoveMember("PID");
    QFile file{f.dir.filePath("saved.layer")};
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(jsonToByteArray(json));
    file.close();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file.fileName())});

    const auto lengths = [&] {
      std::vector<double> res;
      for(auto& c : f.launcher.clips)
        if(&c != &clip)
          res.push_back(c.content().duration.defaultDuration().msec());
      for(auto& c : f.track.clips)
        res.push_back(c.content().duration.defaultDuration().msec());
      return res;
    };
    const auto drop = [&](QGraphicsItem& on, QPointF pos) {
      QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
      ev.setMimeData(&mime);
      ev.setPos(pos);
      ev.setScenePos(on.mapToScene(pos));
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      ev.setDropAction(Qt::CopyAction);
      f.scene.sendEvent(&on, &ev);
      score::test::spin(20);
    };
    drop(f.view, f.cell(1, 1));
    CHECK(lengths() == std::vector{3000.});
    drop(*f.below.view, {100., 50.});
    CHECK(lengths() == std::vector{3000., 3000.});
  });
}

TEST_CASE("A layer can go while a drop asks what it becomes", "[launcher][clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& handlers = const_cast<Process::ProcessDropHandlerList&>(
        f.ctx.app.interfaces<Process::ProcessDropHandlerList>());
    handlers.insert(std::make_unique<HandlerOf<Midi::ProcessModel>>());
    handlers.insert(std::make_unique<HandlerOf<Media::Sound::ProcessModel>>());
    QFile file{f.dir.filePath("one.zzclip")};
    REQUIRE(file.open(QIODevice::WriteOnly));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file.fileName())});

    const bool inTrack = GENERATE(false, true);
    auto& layer = inTrack ? f.below : f.grid;
    const auto midi = f.ctx.app.interfaces<Process::ProcessFactoryList>()
                          .get(Metadata<ConcreteKey_k, Midi::ProcessModel>::get())
                          ->prettyName();
    score::test::MenuDriver menus;
    menus.answer = [&](QMenu& m) {
      delete std::exchange(layer.presenter, nullptr);
      score::test::click(m, midi);
    };
    const auto index = f.doc.commandStack().currentIndex();
    QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
    const QPointF pos = inTrack ? QPointF{100., 50.} : f.cell(0, 0);
    ev.setPos(pos);
    ev.setScenePos(layer.view->mapToScene(pos));
    ev.setMimeData(&mime);
    f.scene.sendEvent(layer.view, &ev);
    CHECK(menus.shown == 1);
    CHECK(f.doc.commandStack().currentIndex() == index);
  });
}

TEST_CASE("Delete is about what was clicked in the grid", "[launcher][gui][keys]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 0, "b");
    f.clip(0, 1, "c");
    auto& stack = f.ctx.selectionStack;
    const auto selectOther = [&] {
      score::SelectionDispatcher{stack}.select(f.track);
      CHECK_FALSE(f.launcher.selection.get());
    };
    const auto& p = f.grid.presenter;

    selectOther();
    f.click(f.view.rect({0, -1}).topLeft() + QPointF{20., 10.});
    CHECK(stack.currentSelection().size() == 1);
    CHECK(f.launcher.selection.get());
    const auto lane = f.launcher.lanes()[0].id;
    f.step("a lane", [&] { CHECK(p->remove()); }, [&] {
      REQUIRE(f.launcher.lanes().size() == 1);
      CHECK_FALSE(f.launcher.lane(lane));
      CHECK(f.launcher.clips.size() == 1);
    });

    const auto index = f.doc.commandStack().currentIndex();
    // The corner below, past the lanes, an empty cell, a button
    const auto r = f.view.boundingRect();
    for(const auto& pos :
        {QPointF{r.right() - 5., r.center().y()}, f.cell(1, 1), f.center(Spot::StopAll)})
    {
      INFO(pos.x() << " " << pos.y());
      selectOther();
      f.click(pos);
      CHECK(f.launcher.selection.get());
      CHECK(p->remove());
      CHECK(p->cut());
      CHECK(p->copy());
    }
    CHECK(f.doc.commandStack().currentIndex() == index);

    // As a click on the title of the process does
    f.scene.setFocusItem(nullptr);
    CHECK_FALSE(p->remove());

    f.click(f.cell(-1, 0) - QPointF{20., 0.});
    const auto scene = f.launcher.rows()[0].scene;
    f.step("a scene", [&] { CHECK(p->remove()); }, [&] {
      REQUIRE(f.launcher.rows().size() == 1);
      CHECK(f.launcher.rows()[0].scene != scene);
      CHECK(f.launcher.clips.size() == 1);
      const auto now = f.doc.commandStack().currentIndex();
      CHECK(p->remove());
      CHECK(f.doc.commandStack().currentIndex() == now);
    });
    f.click(f.cell(-1, 0) - QPointF{20., 0.});
    f.step("it is cut", [&] { CHECK(p->cut()); }, [&] {
      CHECK(f.launcher.rows().size() == 1);
      CHECK(f.launcher.clips.size() == 1);
    });

    selectOther();
    f.click(f.cell(0, 0));
    f.step("a clip", [&] { CHECK(p->remove()); }, [&] {
      CHECK(f.launcher.clips.size() == 2);
      CHECK(f.launcher.lanes().size() == 2);
    });
  });
}

TEST_CASE("A scene is duplicated with its clips", "[launcher][gui][keys]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 0, "b");
    f.clip(0, 1, "c");
    const auto named = [&](const char* name) {
      std::vector<CellIndex> res;
      for(const auto& c : f.launcher.clips)
        if(c.metadata().getName().startsWith(QLatin1String(name)))
          res.push_back(f.where(c));
      std::ranges::sort(res, {}, [](CellIndex i) { return std::pair{i.row, i.lane}; });
      return res;
    };
    f.click(f.cell(-1, 0) - QPointF{20., 0.});
    f.step("a row", [&] { f.key(Qt::Key_D, Qt::ControlModifier); }, [&] {
      CHECK(f.launcher.rows().size() == 3);
      CHECK(named("a") == std::vector<CellIndex>{{0, 0}, {0, 1}});
      CHECK(named("b") == std::vector<CellIndex>{{1, 0}, {1, 1}});
      CHECK(named("c") == std::vector<CellIndex>{{0, 2}});
      CHECK(f.grid.presenter->remove());
      CHECK(named("a").size() == 1);
      CHECK(named("b").size() == 1);
      f.doc.commandStack().undo();
    });

    // Where the two have room together
    f.click(f.cell(0, 0));
    Selection two;
    for(const auto& c : f.launcher.clips)
      if(f.where(c).row == 0)
        two.append(c);
    score::SelectionDispatcher{f.ctx.selectionStack}.select(two);
    f.step("some clips", [&] {
      f.key(Qt::Key_D, Qt::ControlModifier);
    }, [&] {
      CHECK(named("a") == std::vector<CellIndex>{{0, 0}, {0, 2}});
      CHECK(named("b") == std::vector<CellIndex>{{1, 0}, {1, 2}});
      CHECK(named("c") == std::vector<CellIndex>{{0, 1}});
    });
  });
}

TEST_CASE("The menus of the grid say the keys of its headers", "[launcher][gui][keys][menus]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(0, 1, "b");
    f.clip(1, 0, "c");
    const auto lane = f.view.rect({0, -1}).topLeft() + QPointF{20., 10.};
    const auto scene = f.cell(-1, 0) - QPointF{20., 0.};
    const auto keyOf = [&](QPointF pos, const char* action) {
      QMenu m;
      f.grid.presenter->fillContextMenu(
          m, {}, f.view.mapToScene(pos),
          f.pctx.app.applicationPlugin<Process::ApplicationPlugin>()
              .layerContextMenuRegistrar());
      for(auto a : m.actions())
        if(a->text() == QLatin1String(action))
          return a->shortcut();
      FAIL("no such action: " << action);
      return QKeySequence{};
    };
    const QKeySequence del{QKeySequence::Delete};
    CHECK(keyOf(scene, "Remove the scene and its clips") == del);
    CHECK(keyOf(lane, "Remove the lane and its clips") == del);
    CHECK(keyOf(lane, "Duplicate") == QKeySequence{Qt::CTRL | Qt::Key_D});

    f.click(lane);
    f.step("a lane", [&] { f.key(Qt::Key_D, Qt::ControlModifier); }, [&] {
      CHECK(f.launcher.lanes().size() == 3);
      CHECK(f.launcher.clips.size() == 5);
    });
  });
}

TEST_CASE("A scene is duplicated whole, wherever it is asked", "[launcher][gui][scenes]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    f.clip(0, 1, "b");
    auto& itv = score::test::base_interval(f.doc);
    const auto scene = a.scene();
    const auto submit = [&](auto* cmd) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
    };
    submit(new Scenario::Command::SetSceneMessages{
        itv, scene,
        State::MessageList{{*State::parseAddressAccessor(QStringLiteral("a:/b")), 1.f}}});
    submit(new Scenario::Command::SetSceneColor{
        itv, scene, score::ColorRef{&score::Skin::Pulse1}});
    submit(new Scenario::Command::SetSceneTrigger{
        itv, scene, *State::parseExpression(QStringLiteral("{ %a:/c% > 0.5 }"))});
    const auto name = itv.scenes()->find(scene)->name;

    const auto check = [&] {
      REQUIRE(itv.scenes()->scenes.size() == 3);
      const auto& from = itv.scenes()->scenes[0];
      const auto& copy = itv.scenes()->scenes[1];
      CHECK(from.id == scene);
      CHECK(copy.name == name + ".1");
      CHECK(copy.color == from.color);
      CHECK(copy.messages == from.messages);
      CHECK(State::identical(copy.trigger, from.trigger));
      CHECK(f.launcher.clips.size() == 3);
      CHECK(f.launcher.at(f.launcher.lanes()[0].id, copy.id));
      CHECK(!f.launcher.at(f.launcher.lanes()[0].id, itv.scenes()->scenes[2].id)
                 ->metadata()
                 .getName()
                 .startsWith("a"));
    };
    f.click(f.center(Spot::Scene, {-1, 0}));
    f.step("in the launcher", [&] {
      QMenu m;
      f.grid.presenter->fillContextMenu(
          m, {}, f.view.mapToScene(f.center(Spot::Scene, {-1, 0})),
          f.pctx.app.applicationPlugin<Process::ApplicationPlugin>()
              .layerContextMenuRegistrar());
      for(auto act : m.actions())
      {
        if(act->text() == QObject::tr("Rename"))
          CHECK(act->shortcut() == QKeySequence{Qt::Key_F2});
        if(act->text() == QObject::tr("Duplicate"))
        {
          CHECK(act->shortcut() == QKeySequence{Qt::CTRL | Qt::Key_D});
          act->trigger();
        }
      }
    }, [&] {
      check();
      // The copy is what the keys are for
      f.key(Qt::Key_F2);
      f.type("Copy");
      CHECK(itv.scenes()->scenes[1].name == "Copy");
    });
    f.step("in the list of the interval", [&] {
      Scenario::ScenesWidget w{itv, f.ctx, nullptr};
      w.show();
      score::test::spin(20);
      auto list = w.findChild<QListWidget*>("SceneList");
      REQUIRE(list);
      const auto at = list->visualItemRect(list->item(0)).center();
      QContextMenuEvent e{
          QContextMenuEvent::Mouse, at, list->viewport()->mapToGlobal(at)};
      QApplication::sendEvent(list->viewport(), &e);
      auto menu = w.findChild<QMenu*>("SceneMenu");
      REQUIRE(menu);
      for(auto act : menu->actions())
        if(act->text() == QObject::tr("Duplicate"))
          act->trigger();
      menu->close();
      score::test::spin(20);
    }, check);
  });
}

TEST_CASE("The grid says what is about to play", "[launcher][gui][paint][scenes]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(0, 1, "b");
    auto& itv = const_cast<Scenario::IntervalModel&>(
        *Scenario::closestParentWithScenes(f.launcher).interval);
    const auto drawn = [&](const QRectF& r) {
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      f.scene.render(&p, QRectF{img.rect()}, f.view.mapRectToScene(r));
      return img;
    };
    const auto shown
        = [&](int row) { return drawn(f.view.rect(Spot::LaunchClip, {0, row})); };
    const auto title
        = [&](int row) { return drawn(f.view.rect(Spot::Scene, {-1, row})); };
    const auto a = shown(0), b = shown(1);
    Process::SceneStatus status;
    status.running = true;
    status.current = f.launcher.rows()[0].scene;
    status.pending = f.launcher.rows()[1].scene;
    itv.setSceneStatus(status);
    CHECK(shown(0) == a);
    CHECK(shown(1) != b);
    const auto first = title(0), waits = title(1);
    status.wait = TimeVal{int64_t(2.3 * ossia::quarter_duration<double>)};
    itv.setSceneStatus(status);
    const auto counted = title(1);
    CHECK(counted != waits);
    status.wait = TimeVal{int64_t(1.3 * ossia::quarter_duration<double>)};
    itv.setSceneStatus(status);
    CHECK(title(1) != counted);
    CHECK(title(0) == first);
    score::test::spin(50);
    {
      Repaints r{*f.gv.viewport()};
      score::test::spin(600);
      CHECK(r.area() > 0.);
      CHECK(r.area() < 0.5 * f.view.width() * f.view.height());
    }
    status.pending.reset();
    itv.setSceneStatus(status);
    CHECK(shown(1) == b);
    itv.setSceneStatus({});

    // Launched before the interval plays
    const auto launch = [&] { return drawn(f.view.rect(Spot::LaunchScene, {-1, 1})); };
    const auto rest = launch();
    status = {};
    status.pending = f.launcher.rows()[1].scene;
    itv.setSceneStatus(status);
    // Lit half of the time
    CHECK(score::test::wait_until([&] { return launch() != rest; }, 1000));
    score::test::spin(50);
    {
      Repaints r{*f.gv.viewport()};
      score::test::spin(600);
      CHECK(r.area() > 0.);
      CHECK(r.area() < 0.5 * f.view.width() * f.view.height());
    }
    itv.setSceneStatus({});
    CHECK(launch() == rest);

    CHECK(beats(TimeVal{int64_t(2.3 * ossia::quarter_duration<double>)}) == "2.3");
  });
}

TEST_CASE("The cells say how they are played", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    // The smallest cells there are
    f.grid.presenter->setHeight(55.);
    f.grid.presenter->setWidth(300., 300.);
    REQUIRE(f.view.rect({0, 0}).height() <= 20.);
    const auto shown = [&](LaunchMode mode, FollowKind follow) {
      EditBuilder e{f.ctx};
      auto p = a.placement();
      p.launch.mode = mode;
      p.launch.follow.kind = follow;
      e.place(a, p);
      if(auto res = e.finish(); !res.empty())
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            new Command::SetClipsLaunch{std::move(res)});
      const auto r = f.view.rect({0, 0});
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter painter{&img};
      f.scene.render(&painter, QRectF{img.rect()}, f.view.mapRectToScene(r));
      return img;
    };
    std::vector<QImage> images;
    using enum LaunchMode;
    for(const auto& [mode, follow] :
        {std::pair{Trigger, FollowKind::None}, {Toggle, FollowKind::None},
         {Gate, FollowKind::None}, {Retrigger, FollowKind::None},
         {Trigger, FollowKind::Next}, {Trigger, FollowKind::Previous},
         {Trigger, FollowKind::Stop}, {Trigger, FollowKind::Random},
         {Toggle, FollowKind::Next}})
    {
      images.push_back(shown(mode, follow));
      for(std::size_t i = 0; i + 1 < images.size(); i++)
      {
        INFO(i << " " << images.size() - 1);
        CHECK(images[i] != images.back());
      }
    }
    f.mouse(QEvent::MouseMove, f.cell(0, 0));
    CHECK(f.view.toolTip().contains("Toggle"));
    CHECK(f.view.toolTip().contains("next"));
  });
}

TEST_CASE("The scene which plays has the colour of what is on", "[launcher][gui][paint][scenes]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    auto& itv = const_cast<Scenario::IntervalModel&>(
        *Scenario::closestParentWithScenes(f.launcher).interval);
    const auto has = [&](Spot spot, const QColor& c) {
      QApplication::processEvents();
      const auto r = f.view.rect(spot, {-1, 0});
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      f.scene.render(&p, QRectF{img.rect()}, f.view.mapRectToScene(r));
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(img.pixel(x, y) == c.rgb())
            return true;
      return false;
    };
    const auto fill = score::mix(
        Scenario::sceneBackground(),
        f.launcher.rows()[0].color.getBrush().color(), 0.38);
    const auto on = Process::iconColor(Process::IconState::On, fill);
    const auto played
        = Process::Style::instance().IntervalPlayFill().lighter.brush.color();
    CHECK_FALSE(has(Spot::LaunchScene, on));
    Process::SceneStatus status;
    status.running = true;
    status.current = f.launcher.rows()[0].scene;
    itv.setSceneStatus(status);
    f.launcher.setStatus(
        {{f.launcher.lanes()[0].id, {.playing = f.launcher.clips.begin()->id()}}});
    CHECK(has(Spot::LaunchScene, on));
    CHECK_FALSE(has(Spot::LaunchScene, played));

    // Its clips are stopped: only its ground says that it is the current one
    f.launcher.setStatus({{f.launcher.lanes()[0].id, {}}});
    CHECK_FALSE(has(Spot::LaunchScene, on));
    CHECK(has(Spot::LaunchScene, fill));
    itv.setSceneStatus({});
    CHECK_FALSE(has(Spot::LaunchScene, fill));

    // In the corner, light blue only while something plays, or is recorded
    f.launcher.setExecuting(false);
    const auto header = Process::GridStyle::instance().header;
    const auto light = Process::iconColor(Process::IconState::On, header);
    CHECK_FALSE(has(Spot::StopAll, light));
    CHECK(has(Spot::StopAll, Process::iconColor(Process::IconState::Off, header)));
    f.launcher.setRecording(true);
    CHECK(has(Spot::Record, light));
    f.launcher.setRecording(false);
  });
}

TEST_CASE("The signs of a line of the launcher are on one height", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.launcher.setExecuting(false);
    const auto& style = Process::GridStyle::instance();
    for(const double scale : {1., 2.})
    {
      CAPTURE(scale);
      const auto middle = [&](const QRectF& r, auto isInk) {
        QImage img{(r.size() * scale).toSize(), QImage::Format_ARGB32_Premultiplied};
        img.fill(Qt::black);
        QPainter p{&img};
        f.scene.render(&p, QRectF{img.rect()}, f.view.mapRectToScene(r));
        p.end();
        int top = img.height(), bottom = -1;
        for(int y = 0; y < img.height(); y++)
          for(int x = 0; x < img.width(); x++)
            if(isInk(img.pixelColor(x, y)))
            {
              top = std::min(top, y);
              bottom = std::max(bottom, y);
            }
        REQUIRE(bottom >= top);
        return r.y() + (top + bottom + 1) / (2. * scale);
      };
      const auto is = [](const QColor& c) {
        return [rgb = c.rgb()](const QColor& p) { return p.rgb() == rgb; };
      };
      const auto off = Process::iconColor(Process::IconState::Off, style.header);
      const auto on = Process::iconColor(Process::IconState::On, style.header);
      // A lane: its volume and what stops it
      const auto stop = middle(f.view.rect(Spot::StopLane, {0, -1}), is(off));
      CHECK(stop == middle(f.view.rect(Spot::Volume, {0, -1}), is(style.accent)));
      // The corner
      const auto all = middle(f.view.rect(Spot::StopAll), is(off));
      f.launcher.setRecording(true);
      CHECK(std::abs(all - middle(f.view.rect(Spot::Record), is(on))) <= 0.5);
      f.launcher.setRecording(false);
    }
  });
}

TEST_CASE("A video effect is shown as an audio effect", "[launcher][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(0, 0, "shader");
    const auto shader = UuidKey<Process::ProcessModel>::fromString(
        QString{"74ca45ff-92c9-44a0-8f1a-754dea05ee1b"});
    if(!f.ctx.app.interfaces<Process::ProcessFactoryList>().get(shader))
      SKIP("the gfx plug-in is not built");
    const auto cell = [&] {
      QApplication::processEvents();
      const auto r = f.view.rect({0, 0});
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      f.scene.render(&p, QRectF{img.rect()}, f.view.mapRectToScene(r));
      return img;
    };
    const auto empty = cell();
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::AddOnlyProcessToInterval{
            c.content(), shader, {}, QPointF{}});
    auto& proc = *score::test::played_by(c.content()).front();
    CHECK(f.ctx.app.interfaces<Process::ThumbnailPainterList>().find(proc) == nullptr);
    // The name of its block
    const auto before = cell();
    proc.metadata().setLabel("HHHH");
    const auto named = cell();
    CHECK(named != before);
    // Which reads on it
    QRect block;
    for(int x = 0; x < named.width(); x++)
      for(int y = 0; y < named.height(); y++)
        if(named.pixel(x, y) != empty.pixel(x, y))
          block |= QRect{x, y, 1, 1};
    REQUIRE(block.width() > 10);
    const QColor ground = named.pixelColor(block.left() + 3, block.center().y());
    double best = 0.;
    for(int x = block.left() + 3; x < block.right() - 2; x++)
      for(int y = block.top() + 3; y < block.bottom() - 2; y++)
        best = std::max(best, score::contrast(named.pixelColor(x, y), ground));
    CHECK(best >= 4.);
  });
}

TEST_CASE("The cells show the nodes of what has no course", "[launcher][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(0, 0, "effects");
    const auto cell = [&] {
      QApplication::processEvents();
      const auto r = f.view.rect({0, 0});
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      f.scene.render(&p, QRectF{img.rect()}, f.view.mapRectToScene(r));
      return img;
    };
    const auto add = [&](QPointF pos) -> Process::ProcessModel& {
      auto cmd = new Scenario::Command::AddOnlyProcessToInterval{
          c.content(),
          UuidKey<Process::ProcessModel>::fromString(
              QString{"f5678806-c431-45c5-ae3a-fae5183380fb"}),
          {}, pos};
      const auto id = cmd->processId();
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
      return c.content().processes.at(id);
    };
    const auto empty = cell();
    const auto columns = [&](const QImage& img) {
      int blocks = 0;
      bool in = false;
      for(int x = 0; x < img.width(); x++)
      {
        bool differs = false;
        // Under its line, which has the icons
        for(int y = img.height() / 4; y < img.height(); y++)
          differs |= img.pixel(x, y) != empty.pixel(x, y);
        blocks += differs && !in;
        in = differs;
      }
      return blocks;
    };
    auto& a = add({0., 0.});
    const auto alone = cell();
    CHECK(columns(alone) == 1);
    // With its name, and not in the colour of its port, which looks like an alert
    {
      const int port = Process::portBrush(Process::PortType::Audio).color().hsvHue();
      int alert = 0;
      for(int x = 0; x < alone.width(); x++)
        for(int y = 0; y < alone.height(); y++)
          if(const QColor p{alone.pixel(x, y)};
             alone.pixel(x, y) != empty.pixel(x, y) && p.hsvSaturation() > 60)
            alert += std::abs((p.hsvHue() - port + 540) % 360 - 180) < 25;
      CHECK(alert == 0);
      a.metadata().setLabel("Other name");
      CHECK(cell() != alone);
      a.metadata().setLabel("");
      CHECK(cell() == alone);
    }
    auto& b = add({400., 0.});
    const auto apart = cell();
    CHECK(columns(apart) == 2);
    auto& model = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(f.doc);
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
        *a.outlets().front(), *b.inlets().front()});
    CHECK(columns(cell()) == 1);
    f.doc.commandStack().undo();
    CHECK(cell() == apart);

    // As without them where only the name fits
    f.grid.presenter->setHeight(110.);
    f.grid.presenter->setWidth(300., 300.);
    REQUIRE(f.view.rect({0, 0}).width() < 130.);
    const auto low = cell();
    f.doc.commandStack().undo();
    CHECK(cell() == low);
  });
}

TEST_CASE("The corner says what the scenes wait for", "[launcher][gui][scenes]")
{
  inFixture([](Fixture& f) {
    CHECK(f.view.hit(f.center(Spot::Quantization)).spot == Spot::Nothing);
    f.clip(0, 0, "a");
    const auto src = Scenario::closestParentWithScenes(f.launcher);
    REQUIRE(src);
    CHECK(f.view.hit(f.center(Spot::Quantization)).spot == Spot::Quantization);

    f.step("chosen", [&] {
      f.click(f.center(Spot::Quantization));
      score::test::spin(50);
      auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      REQUIRE(menu);
      const auto actions = menu->actions();
      const auto it = ossia::find_if(
          actions, [](const QAction* a) { return a->text() == "1/4"; });
      REQUIRE(it != actions.end());
      (*it)->trigger();
      menu->close();
      score::test::spin(20);
    }, [&] {
      CHECK(
          Scenario::closestParentWithScenes(f.launcher).settings->quantization == 4.);
      CHECK(Scenario::sceneQuantizationName(f.launcher) == "1/4");
      CHECK(Launcher::parentQuantization(*f.launcher.clips.begin()) == "Parent (1/4)");
    });
  });
}

TEST_CASE("No playhead goes over a launcher shown alone", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(f.doc);
    auto& gv = pres.view().view();
    pres.startTimeBar();
    score::test::spin(50);
    CHECK(gv.timebarVisible);
    pres.setDisplayedProcess(&f.launcher);
    score::test::spin(50);
    CHECK_FALSE(gv.timebarVisible);
    pres.setDisplayedProcess(&f.track);
    score::test::spin(50);
    CHECK(gv.timebarVisible);
    pres.stopTimeBar();
  });
}

TEST_CASE("The inspector of several clips says what differs", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 0, "b");
    {
      EditBuilder e{f.ctx};
      auto p = a.placement();
      p.settings.gain = 0.5;
      p.settings.end = EndMode::Loop;
      p.launch.mode = LaunchMode::Gate;
      p.launch.legato = true;
      p.launch.lateTolerance = std::chrono::milliseconds{20};
      p.launch.follow.kind = FollowKind::Clip;
      e.place(a, p);
      auto q = b.placement();
      q.settings.length = q.settings.length * 2.;
      e.place(b, q);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SetClipsLaunch{e.finish()});
    }
    const auto make = [&](QList<const IdentifiedObjectAbstract*> objs) {
      auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
          f.ctx, objs, nullptr);
      REQUIRE(ws.size() == 1);
      ws[0]->resize(230, 700);
      ws[0]->show();
      score::test::spin(30);
      return std::unique_ptr<QWidget>{ws[0]};
    };
    const auto field = [&]<typename T>(QWidget& w, const char* name, T*) {
      T* res{};
      for(auto label : w.findChildren<QLabel*>())
        if(label->text() == QLatin1String(name))
          res = qobject_cast<T*>(label->buddy());
      INFO(name);
      REQUIRE(res);
      return res;
    };
    QComboBox* combo{};
    QDoubleSpinBox* real{};
    QSpinBox* number{};
    QCheckBox* check{};
    score::TimeSpinBox* time{};

    {
      const auto w = make({&a, &b});
      CHECK(field(*w, "When pressed", combo)->currentIndex() == -1);
      CHECK(field(*w, "When pressed", combo)->isEnabled());
      CHECK(field(*w, "Follow action", combo)->currentIndex() == -1);
      CHECK(field(*w, "At the end", combo)->currentIndex() == -1);
      CHECK(field(*w, "Legato", check)->checkState() == Qt::PartiallyChecked);
      CHECK(field(*w, "Volume", real)->text() == "Mixed");
      CHECK(field(*w, "Tolerance", number)->text() == "Mixed");
      CHECK(field(*w, "Length", time)->hasPlaceholder());
      CHECK_FALSE(field(*w, "Fade in", time)->hasPlaceholder());

      // Going through them does not change them.
      const auto index = f.doc.commandStack().currentIndex();
      for(auto box : w->findChildren<QAbstractSpinBox*>())
      {
        box->setFocus();
        box->interpretText();
        box->clearFocus();
      }
      for(auto box : w->findChildren<score::TimeSpinBox*>())
        box->editingFinished();
      CHECK(f.doc.commandStack().currentIndex() == index);

      const auto gains = [&] {
        return std::pair{a.clip().settings().gain, b.clip().settings().gain};
      };
      const auto gain = field(*w, "Volume", real);
      f.step("typed, as the first", [&] {
        gain->findChild<QLineEdit*>()->setText("-6");
        gain->interpretText();
        gain->editingFinished();
      }, [&] {
        const double db = std::pow(10., -6. / 20.);
        CHECK(std::abs(gains().first - db) < 1e-6);
        CHECK(gains().first == gains().second);
        CHECK(gain->text() == "-6.0 dB");
      });
      CHECK(gain->text() == "Mixed");
      f.step("arrow", [&] {
        gain->stepUp();
        gain->editingFinished();
      }, [&] {
        CHECK(std::abs(gains().first - std::pow(10., -5. / 20.)) < 0.005);
        CHECK(gains().first == gains().second);
      });
      f.step("legato", [&] { field(*w, "Legato", check)->click(); }, [&] {
        CHECK(a.launch().legato);
        CHECK(b.launch().legato);
      });
      f.step("mode", [&] { field(*w, "When pressed", combo)->setCurrentIndex(1); }, [&] {
        CHECK(a.launch().mode == LaunchMode::Toggle);
        CHECK(b.launch().mode == LaunchMode::Toggle);
      });
    }

    const auto w = make({&a});
    const auto target = field(*w, "Which clip", combo);
    CHECK(target->isEnabled());
    CHECK(target->currentIndex() == -1);
    REQUIRE(target->count() == 2);
    CHECK(target->itemText(1).contains(Launcher::laneName(
        f.launcher.lanes(), *f.launcher.lane(b.lane()))));
    f.step("target", [&] {
      target->setCurrentIndex(target->findData(b.id().val()));
    }, [&] { CHECK(a.launch().follow.clip == b.id()); });
    CHECK(field(*w, "After", number)->text() == "1 loop");

    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::ChangeElementName<Scenario::IntervalModel>{
            a.content(), QString{"renamed"}});
    CHECK(ossia::any_of(w->findChildren<QLineEdit*>(), [](auto edit) {
      return edit->text() == "renamed";
    }));
  });
}

TEST_CASE("The inspector of a launcher keeps its rows when it is low", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    for(int i = 0; i < 4; i++)
      f.clip(i, 0, "a");
    const auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.launcher}, nullptr);
    REQUIRE(ws.size() == 1);
    const std::unique_ptr<QWidget> w{ws[0]};
    w->resize(230, 250);
    w->show();
    score::test::spin(50);
    CHECK(w->height() <= 250);
    const auto page = w->findChild<QScrollArea*>("ProcessInspectorColumn");
    REQUIRE(page);
    int bottom = 0;
    for(auto name : {"SceneStart", "SceneLateTolerance", "FirstNote", "LaneName"})
    {
      INFO(name);
      const auto field = w->findChild<QWidget*>(name);
      REQUIRE(field);
      CHECK(field->height() >= field->minimumSizeHint().height());
      REQUIRE(page->widget()->isAncestorOf(field));
      const int top = field->mapTo(page->widget(), QPoint{}).y();
      CHECK(top >= bottom);
      bottom = top + field->height();
    }
  });
}

TEST_CASE(
    "The fields of a clip have room in a narrow inspector", "[launcher][gui][inspector]")
{
  inFixture([](Fixture& f) {
    const auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.clip(0, 0, "a"), &f.clip(1, 0, "b")}, nullptr);
    REQUIRE(ws.size() == 1);
    const std::unique_ptr<QWidget> w{ws[0]};
    w->resize(230, 900);
    w->show();
    score::test::spin(50);
    const auto times = w->findChildren<score::TimeSpinBox*>();
    REQUIRE(!times.empty());
    for(auto box : times)
      CHECK(box->width() >= 110);
  });
}

TEST_CASE("Time goes to the right in the grid", "[launcher][gui][scroll]")
{
  inFixture([](Fixture& f) {
    for(int i = 0; i < 12; i++)
      f.clip(i % 2, i, QString::number(i));
    const auto cell = [&](int lane, int scene) { return f.view.rect({lane, scene}); };
    CHECK(cell(0, 1).left() == cell(0, 0).right());
    CHECK(cell(0, 1).top() == cell(0, 0).top());
    CHECK(cell(1, 0).top() == cell(0, 0).bottom());
    CHECK(cell(1, 0).left() == cell(0, 0).left());
    const auto header = f.view.rect(Spot::Scene, {-1, 3});
    CHECK(header.left() == cell(0, 3).left());
    CHECK(header.bottom() <= cell(0, 3).top());
    const auto lane = f.view.rect(Spot::Lane, {1, -1});
    CHECK(lane.top() == cell(1, 0).top());
    CHECK(lane.right() <= cell(1, 0).left());

    // To the end: the lanes stay, and what adds a scene is whole
    CHECK(f.view.rect(Spot::AddScene).right() > Fixture::width);
    f.view.scrollBy({1e6, 0.});
    CHECK(f.view.rect(Spot::Lane, {1, -1}) == lane);
    CHECK(cell(0, 0).right() < lane.right());
    const auto add = f.view.rect(Spot::AddScene);
    CHECK(add.right() <= Fixture::width);
    CHECK(f.view.hit(add.center()).spot == Spot::AddScene);
    CHECK(f.view.hit(add.center() - QPointF{0., -100.}).spot != Spot::AddScene);
    // What is under the headers is not hit
    CHECK(f.view.hit(lane.center()).spot != Spot::Cell);
    f.view.showCell({0, 0});
    CHECK(cell(0, 0).left() == lane.right());
  });
}

TEST_CASE("The empty cells show what they can take", "[launcher][gui][drop][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 1, "b");
    const auto drawn = [&](CellIndex i) {
      QApplication::processEvents();
      const auto r = f.view.rect(i);
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      f.scene.render(&p, QRectF{img.rect()}, f.view.mapRectToScene(r));
      return img;
    };
    const auto over = [&](const QMimeData& mime, QPointF pos) {
      const QPoint at = f.gv.mapFromScene(f.view.mapToScene(pos));
      QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &enter);
      QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &move);
    };
    const auto leave = [&] {
      QDragLeaveEvent ev;
      QApplication::sendEvent(f.gv.viewport(), &ev);
    };
    const auto here = drawn({0, 1}), there = drawn({1, 0});

    f.mouse(QEvent::MouseMove, f.cell(0, 1));
    const auto hovered = drawn({0, 1});
    CHECK(hovered != here);
    f.mouse(QEvent::MouseMove, f.cell(0, 0));
    CHECK(drawn({0, 1}) == here);

    const auto path = f.dir.filePath("one.wav");
    score::test::write_ramp_wav(path, 48000, 24000);
    QMimeData file;
    file.setUrls({QUrl::fromLocalFile(path)});
    over(file, f.cell(0, 1));
    const auto lands = drawn({0, 1}), fits = drawn({1, 0});
    CHECK(lands != here);
    CHECK(lands != hovered);
    CHECK(fits != there);
    CHECK(fits != drawn({0, 1}));
    leave();
    CHECK(drawn({0, 1}) == here);
    CHECK(drawn({1, 0}) == there);

    QMimeData unknown;
    unknown.setData("application/x-nothing", "a");
    over(unknown, f.cell(0, 1));
    CHECK(drawn({0, 1}) == here);
    CHECK(drawn({1, 0}) == there);
    leave();
  });
}

TEST_CASE("Files, processes and clips are dropped in the grid", "[launcher][gui][drop]")
{
  inFixture([](Fixture& f) {
    const auto one = f.dir.filePath("one.wav"), two = f.dir.filePath("two.wav");
    score::test::write_ramp_wav(one, 48000, 24000);
    score::test::write_ramp_wav(two, 48000, 48000);
    const auto drop = [&](const QMimeData& mime, QPointF pos) {
      const QPoint at = f.gv.mapFromScene(f.view.mapToScene(pos));
      QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &enter);
      QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &move);
      QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &ev);
      QApplication::processEvents();
    };

    // In an interval without a scene and a launcher without a lane
    QMimeData files;
    files.setUrls({QUrl::fromLocalFile(one), QUrl::fromLocalFile(two)});
    f.step("files", [&] { drop(files, f.cell(0, 0)); }, [&] {
      CHECK(f.launcher.lanes().size() == 1);
      CHECK(f.launcher.rows().size() == 2);
      REQUIRE(f.launcher.clips.size() == 2);
      const auto c
          = f.launcher.at(f.launcher.lanes()[0].id, f.launcher.rows()[0].scene);
      REQUIRE(c);
      CHECK(c->metadata().getName().contains("one"));
      // Nothing in the file says that it is a loop
      CHECK(c->clip().settings().end == EndMode::Stop);
      CHECK(std::abs(c->clip().settings().length.msec() - 500.) < 1.);
    });

    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 0, "b");
    JSONReader r;
    copyCells(r, {&a, &b});
    QMimeData row;
    row.setData(clipsMimeType, r.toByteArray());
    auto& scene = *f.view.scene();
    QEvent activate{QEvent::WindowActivate};
    QApplication::sendEvent(&scene, &activate);
    f.click(f.cell(0, 0));
    const auto edited = [&] {
      return score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
                 f.doc)
          ->focusManager()
          .focusedPresenter();
    };
    CHECK(edited() == f.grid.presenter);
    f.step("a row in a track", [&] {
      drop(row, f.below.view->mapToItem(&f.view, QPointF{100., 50.}));
      // Delete and the arrows are for what was dropped
      CHECK(scene.focusItem() == f.below.view);
      CHECK(edited() == f.below.presenter);
    }, [&] {
      // The second one in a track made for it
      CHECK(f.track.clips.size() == 1);
      int others = 0;
      for(auto& p : score::test::base_interval(f.doc).processes)
        if(auto t = qobject_cast<Track::Model*>(&p); t && t != &f.track)
        {
          others++;
          CHECK(t->clips.size() == 1);
        }
      CHECK(others == 1);
    });
    f.step("a row in the timeline", [&] {
      CHECK(f.ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
          f.ctx, score::test::base_interval(f.doc), {}, row));
    }, [&] {
      int tracks = 0;
      for(auto& p : score::test::base_interval(f.doc).processes)
        if(auto t = qobject_cast<Track::Model*>(&p); t && t != &f.track)
        {
          tracks++;
          CHECK(t->clips.size() == 1);
        }
      CHECK(tracks == 2);
    });

    // From a track, with the mouse
    {
      EditBuilder e{f.ctx};
      e.create(f.track, TimeVal::fromMsecs(1000.), TimeVal::fromMsecs(2000.));
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{e.finish()});
    }
    // It copies, with Ctrl as without
    const auto mods = GENERATE(Qt::KeyboardModifiers{}, Qt::ControlModifier);
    f.step("a clip of a track", [&] {
      f.drag(
          f.below.view->mapToItem(&f.view, QPointF{200., 50.}), f.cell(1, 1), mods);
    }, [&] {
      CHECK(f.track.clips.size() == 1);
      REQUIRE(f.launcher.rows().size() == 2);
      CHECK(f.launcher.at(f.launcher.lanes()[1].id, f.launcher.rows()[1].scene));
    });
  });
}

TEST_CASE("A scene dragged out of the grid is launched where it is dropped", "[launcher][gui][drop]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(0, 1, "b");
    {
      Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
      Launcher::addScene(m, f.launcher);
      m.commit();
    }
    const int row = GENERATE(1, 2);
    CAPTURE(row);
    const bool clips = row == 1;

    // The platform of the test ends the drags at once
    struct Watch final : QObject
    {
      std::unique_ptr<QMimeData> mime;
      bool eventFilter(QObject* o, QEvent* ev) override
      {
        if(ev->type() != QEvent::DeferredDelete)
          return false;
        if(auto drag = qobject_cast<QDrag*>(o); drag && drag->mimeData())
        {
          mime = std::make_unique<QMimeData>();
          for(const auto& format : drag->mimeData()->formats())
            mime->setData(format, drag->mimeData()->data(format));
        }
        return false;
      }
    } watch;
    qApp->installEventFilter(&watch);
    const auto& mime = watch.mime;
    f.mouse(QEvent::MouseButtonPress, f.center(Spot::Scene, {-1, row}));
    f.mouse(QEvent::MouseMove, f.center(Spot::Scene, {-1, row}) + QPointF{10., 0.});
    f.mouse(QEvent::MouseMove, QPointF{10., -100.});
    score::test::spin(100);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    qApp->removeEventFilter(&watch);
    f.mouse(QEvent::MouseButtonRelease, QPointF{10., -100.});
    REQUIRE(mime);
    CHECK(mime->hasFormat(clipsMimeType) == clips);
    REQUIRE(mime->hasFormat(score::mime::messagelist()));

    const auto name = f.launcher.rows()[row].name;
    auto& itv = *Scenario::closestParentWithScenes(f.launcher).interval;
    REQUIRE(!itv.scriptable());
    const auto address = LocalTree::scriptableAddress(itv).toString() + "/scene/launch";
    const auto message = [&](const State::MessageList& l) {
      return l.size() == 1 && l[0].address.address.toString() == address
             && l[0].value == ossia::value{name.toStdString()};
    };
    auto& state = score::test::some_state(f.doc);
    f.step("on a state", [&] {
      state.messages().dropMimeData(mime.get(), Qt::CopyAction, 0, 0, {});
    }, [&] { CHECK(message(flatten(state.messages().rootNode()))); });

    // Among the scenes of a launcher, its clips are what is dropped
    const auto at = f.gv.mapFromScene(f.view.mapToScene(f.center(Spot::Scene, {-1, 0})));
    const auto drop = [&] {
      QDragEnterEvent enter{at, Qt::CopyAction, mime.get(), Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &enter);
      QDragMoveEvent over{at, Qt::CopyAction, mime.get(), Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &over);
      QDropEvent drop{QPointF{at}, Qt::CopyAction, mime.get(), Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &drop);
    };
    if(clips)
      f.step("on a scene", drop, [&] { CHECK(f.launcher.clips.size() >= 2); });
    const auto scenes = itv.scenes();
    REQUIRE(scenes);
    for(const auto& scene : scenes->scenes)
      CHECK(scene.messages.empty());
  });
}

TEST_CASE("A drag that comes back moves only what it took", "[launcher][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    f.clip(0, 1, "b");
    const auto id = a.id();
    enum Change
    {
      Nothing,
      Replaced,
      Removed,
      Moved
    };
    const int meanwhile = GENERATE(Nothing, Replaced, Removed, Moved);
    CAPTURE(meanwhile);
    auto& stack = f.doc.commandStack();

    JSONReader r;
    copyCells(r, {&a});
    QMimeData mime;
    mime.setData(clipsMimeType, r.toByteArray());

    f.mouse(QEvent::MouseButtonPress, f.cell(0, 0));
    f.mouse(QEvent::MouseMove, f.cell(0, 0) + QPointF{10., 0.});
    {
      // Out of the launcher. Without what is posted, which would start the drag
      // of the platform: what follows is what happens during it.
      const QPointF out{f.gv.mapFromScene(f.view.mapToScene(QPointF{10., -100.}))};
      QMouseEvent leave{
          QEvent::MouseMove, out, f.gv.viewport()->mapToGlobal(out), Qt::NoButton,
          Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &leave);
    }

    if(meanwhile == Replaced || meanwhile == Removed)
    {
      EditBuilder e{f.ctx};
      e.remove(f.launcher.clips.at(id));
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::RemoveClips{e.finish()});
    }
    if(meanwhile == Replaced)
      stack.undo();
    if(meanwhile == Moved)
    {
      Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
      Launcher::moveClips(m, f.launcher, {&f.launcher.clips.at(id)}, {1, 0}, false);
      m.commit();
    }
    const int index = stack.currentIndex();

    const QPoint at = f.gv.mapFromScene(f.view.mapToScene(f.cell(0, 2)));
    QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &enter);
    QDragMoveEvent over{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &over);
    QDropEvent drop{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &drop);
    f.mouse(QEvent::MouseButtonRelease, QPointF{10., -100.});

    CHECK(stack.currentIndex() == index + (meanwhile == Nothing ? 1 : 0));
    if(meanwhile == Removed)
      CHECK(f.launcher.clips.size() == 1);
    else
      CHECK(f.where(f.launcher.clips.at(id))
            == (meanwhile == Nothing    ? CellIndex{0, 2}
                : meanwhile == Replaced ? CellIndex{0, 0}
                                        : CellIndex{1, 0}));
  });
}

TEST_CASE("Clips of several tracks take one lane per track", "[launcher][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& other = Fixture::add<Track::Model>(f.doc);
    Layer last{other, f.pctx, &f.root, 420., Fixture::width, 100.};
    f.clip(0, 0, "there");
    EditBuilder e{f.ctx};
    const auto create = [&](Track::Model& track, double start, const QString& name) {
      return e.create(
          track, TimeVal::fromMsecs(start), TimeVal::fromMsecs(2000.),
          [&](TrackClip& c) { c.metadata().setName(name); });
    };
    const auto a = create(f.track, 1000., "a"), b = create(f.track, 4000., "b"),
               c = create(other, 2500., "c");
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{e.finish()});

    f.step("clips of two tracks", [&] {
      Selection s;
      s.append(f.track.clips.at(a));
      s.append(f.track.clips.at(b));
      s.append(other.clips.at(c));
      score::SelectionDispatcher{f.ctx.selectionStack}.select(s);
      f.drag(f.below.view->mapToItem(&f.view, QPointF{200., 50.}), f.cell(1, 0), {});
    }, [&] {
      CHECK(f.track.clips.size() == 2);
      CHECK(other.clips.size() == 1);
      REQUIRE(f.launcher.lanes().size() == 3);
      REQUIRE(f.launcher.rows().size() == 2);
      const auto name = [&](int lane, int row) {
        const auto clip = f.launcher.at(
            f.launcher.lanes()[lane].id, f.launcher.rows()[row].scene);
        return clip ? clip->metadata().getName() : QString{};
      };
      CHECK(name(1, 0).startsWith("a"));
      CHECK(name(1, 1).startsWith("b"));
      CHECK(name(2, 0).startsWith("c"));
      CHECK(name(2, 1).isEmpty());
    });
  });
}

TEST_CASE("The menu is the one of what is clicked", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 0, "b");
    f.click(f.cell(0, 0));
    CHECK(a.selection.get());
    f.mouse(QEvent::MouseButtonPress, f.cell(1, 0), {}, Qt::RightButton);
    f.mouse(QEvent::MouseButtonRelease, f.cell(1, 0), {}, Qt::RightButton);
    CHECK(!a.selection.get());
    CHECK(b.selection.get());
    CHECK(f.menu(f.cell(1, 0)).contains(QObject::tr("Remove clips")));
    for(auto name : {"Cut", "Copy", "Paste here"})
      CHECK(f.menu(f.cell(1, 0)).contains(QObject::tr(name)));
    CHECK(f.menu(f.cell(1, 1)).contains(QObject::tr("Paste here")));
    CHECK(f.menu(f.center(Spot::Scene, {-1, 0})).contains(QObject::tr("Launch the scene")));
    CHECK(f.menu(f.center(Spot::Lane, {0, -1})).contains(QObject::tr("Ignore the scenes")));
  });
}

TEST_CASE("When the scenes start is set from the launcher", "[launcher][gui][scenes]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    auto& itv = score::test::base_interval(f.doc);
    REQUIRE(itv.scenes());
    auto& stack = f.doc.commandStack();
    const auto quantization = [&] { return itv.scenes()->quantization; };

    // Its menus
    const auto choose = [&](QPointF pos, const QString& rate,
                            const QString& in = QObject::tr("Scenes start on")) {
      QMenu m;
      f.grid.presenter->fillContextMenu(
          m, {}, f.view.mapToScene(pos),
          f.pctx.app.applicationPlugin<Process::ApplicationPlugin>()
              .layerContextMenuRegistrar());
      QString checked;
      for(auto a : m.actions())
        if(a->text() == in)
        {
          REQUIRE(a->menu());
          for(auto choice : a->menu()->actions())
            if(choice->isChecked())
              checked += choice->text();
          for(auto choice : a->menu()->actions())
            if(choice->text() == rate)
              choice->trigger();
        }
      return checked;
    };
    const auto scene = f.center(Spot::Scene, {-1, 0});
    const auto index = stack.currentIndex();
    const auto elsewhere = f.center(Spot::AddScene);
    CHECK(choose(elsewhere, "1 bar") == "Parent");
    CHECK(quantization() == 1.);
    CHECK(stack.currentIndex() == index + 1);
    CHECK(choose(elsewhere, "1 bar") == "1 bar");
    CHECK(stack.currentIndex() == index + 1);

    // On a scene, its own
    const auto& a = *f.launcher.clips.begin();
    CHECK(Launcher::parentQuantization(a) == "Parent (1 bar)");
    CHECK(choose(scene, "1/4").isEmpty());
    CHECK(choose(scene, "1/4", QObject::tr("Start on")) == "Parent");
    CHECK(itv.scenes()->find(a.scene())->quantization == 4.);
    CHECK(quantization() == 1.);
    CHECK(Launcher::parentQuantization(a) == "Parent (1/4)");
    stack.undo();

    CHECK(choose(elsewhere, "Free") == "1 bar");
    CHECK(quantization() == 0.);

    // Its inspector, along with what else changes it
    const auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.launcher}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> inspector{widgets[0]};
    auto start = inspector->findChild<score::QuantificationWidget*>("SceneStart");
    auto late = inspector->findChild<QSpinBox*>("SceneLateTolerance");
    REQUIRE(start);
    REQUIRE(late);
    CHECK(start->quantification() == 0.);
    stack.undo();
    CHECK(start->quantification() == 1.);
    start->setCurrentIndex(0);
    CHECK(!quantization());
    late->setValue(80);
    late->editingFinished();
    CHECK(itv.scenes()->lateTolerance.count() == 80);
    CHECK(start->parentWidget()->minimumSizeHint().width() <= 200);

    // The ports scroll rather than the lanes being squashed
    inspector->resize(250, 600);
    inspector->show();
    QApplication::processEvents();
    for(auto edit : inspector->findChildren<QDoubleSpinBox*>())
      if(edit->isVisible())
        CHECK(edit->height() >= edit->sizeHint().height());
  });
}

TEST_CASE("The first note is chosen, and the rows say theirs", "[launcher][gui][notes]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a", false);
    f.clip(0, 1, "b", false);
    auto& stack = f.doc.commandStack();
    const auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.launcher}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> inspector{widgets[0]};
    auto note = inspector->findChild<QSpinBox*>("FirstNote");
    REQUIRE(note);
    CHECK(note->text() == "C2 36");

    const auto index = stack.currentIndex();
    auto edit = note->findChild<QLineEdit*>();
    REQUIRE(edit);
    for(auto [typed, n, shown] :
        {std::tuple{"c4", 60, "C4 60"}, std::tuple{"61", 61, "C#4 61"},
         std::tuple{"D-1 2", 2, "D-1 2"}, std::tuple{"nothing", 2, "D-1 2"}})
    {
      INFO(typed);
      edit->setText(typed);
      note->interpretText();
      note->editingFinished();
      CHECK(f.launcher.firstNote() == n);
      CHECK(note->text() == shown);
    }
    CHECK(stack.currentIndex() == index + 3);
    stack.undo();
    stack.undo();
    CHECK(f.launcher.firstNote() == 60);
    CHECK(note->text() == "C4 60");

    const auto tip = [&](Spot spot, int row) {
      f.mouse(QEvent::MouseMove, {1., 1.});
      f.mouse(QEvent::MouseMove, f.center(spot, {-1, row}));
      return f.view.toolTip();
    };
    CHECK(tip(Spot::Scene, 0).endsWith("\nNote: C4 60"));
    CHECK(tip(Spot::LaunchScene, 1).endsWith("\nNote: C#4 61"));
    CHECK_FALSE(tip(Spot::AddScene, -1).contains("Note"));
    note->setValue(127);
    note->editingFinished();
    CHECK(tip(Spot::LaunchScene, 0).endsWith("\nNote: G9 127"));
    CHECK_FALSE(tip(Spot::Scene, 1).contains("Note:"));
    CHECK(tip(Spot::Scene, 1).contains("No note"));

    // Which rows have one is said next to it.
    const auto mapped = inspector->findChild<QLabel*>("MappedScenes");
    REQUIRE(mapped);
    CHECK(mapped->isVisibleTo(inspector.get()));
    CHECK(mapped->text().startsWith("1 of 2 "));
    const auto marked = f.shot("past_the_notes");
    note->setValue(126);
    note->editingFinished();
    CHECK_FALSE(mapped->isVisibleTo(inspector.get()));
    CHECK_FALSE(tip(Spot::Scene, 1).contains("No note"));
    f.mouse(QEvent::MouseMove, {1., 1.});
    CHECK(f.shot("within_the_notes") != marked);
  });
}

TEST_CASE("The name in the first note can be edited alone", "[launcher][gui][notes]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a", false);
    const auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.launcher}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> inspector{widgets[0]};
    auto note = inspector->findChild<QSpinBox*>("FirstNote");
    REQUIRE(note);
    auto edit = note->findChild<QLineEdit*>();
    REQUIRE(edit);
    note->setValue(60);
    note->editingFinished();
    REQUIRE(note->text() == "C4 60");

    for(auto [typed, n, shown] :
        {std::tuple{"C3 60", 48, "C3 48"}, std::tuple{"C3 61", 61, "C#4 61"},
         std::tuple{"C#4", 61, "C#4 61"}, std::tuple{"C#4 127", 127, "G9 127"}})
    {
      INFO(typed);
      edit->setText(typed);
      note->interpretText();
      note->editingFinished();
      CHECK(f.launcher.firstNote() == n);
      CHECK(note->text() == shown);
    }
  });
}

TEST_CASE("Undoing leaves the keyboard on what is selected", "[launcher][gui][keys]")
{
  inFixture([](Fixture& f) {
    auto& intro = f.clip(0, 0, "Intro");
    f.click(f.cell(0, 0));
    const auto index = f.doc.commandStack().currentIndex();
    const auto rename = [&](const QString& to) {
      f.key(Qt::Key_F2);
      f.type(to);
    };

    SECTION("a duplicated clip")
    {
      f.key(Qt::Key_D, Qt::ControlModifier);
      REQUIRE(f.launcher.clips.size() == 2);
      f.doc.commandStack().undo();
      REQUIRE(f.doc.commandStack().currentIndex() == index);
      REQUIRE(f.launcher.rows().size() == 1);
      score::test::spin(30);
      rename("Verse");
      CHECK(intro.metadata().getName() == "Verse");
    }
    SECTION("a duplicated scene")
    {
      f.click(f.center(Spot::Scene, {-1, 0}));
      f.key(Qt::Key_D, Qt::ControlModifier);
      REQUIRE(f.launcher.rows().size() == 2);
      f.doc.commandStack().undo();
      score::test::spin(30);
      rename("Verse");
      CHECK(f.launcher.rows()[0].name == "Verse");
    }
    SECTION("an added lane")
    {
      f.click(f.center(Spot::AddLane, {1, -1}));
      f.type("Two");
      REQUIRE(f.launcher.lanes().size() == 2);
      f.click(f.cell(1, 0));
      while(f.launcher.lanes().size() == 2)
        f.doc.commandStack().undo();
      score::test::spin(30);
      rename("Verse");
      CHECK(intro.metadata().getName() == "Verse");
    }
  });
}

TEST_CASE("Copying to tracks leaves the clipboard", "[launcher][gui][menus]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 0, "b");
    const bool scene = GENERATE(false, true);
    CAPTURE(scene);
    const auto tracks = [&] {
      return ossia::count_if(
          score::test::base_interval(f.doc).processes,
          [](auto& p) { return qobject_cast<const Track::Model*>(&p); });
    };
    const auto before = tracks();
    QApplication::clipboard()->setText("a score of notes");
    const auto pos = scene ? f.center(Spot::Scene, {-1, 0}) : f.cell(0, 0);
    if(!scene)
      f.click(pos);
    f.step("copy", [&] {
      QMenu m;
      f.grid.presenter->fillContextMenu(
          m, {}, f.view.mapToScene(pos),
          f.pctx.app.applicationPlugin<Process::ApplicationPlugin>()
              .layerContextMenuRegistrar());
      const auto actions = m.actions();
      const auto act = ossia::find_if(
          actions, [](auto a) { return a->text() == "Copy to tracks"; });
      REQUIRE(act != actions.end());
      (*act)->trigger();
    }, [&] { CHECK(tracks() == before + (scene ? 2 : 1)); });
    CHECK(QApplication::clipboard()->text() == "a score of notes");
  });
}

TEST_CASE("Clips loop with the key of the tracks", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 0, "b");
    const auto end = [](const LauncherClip& c) { return c.clip().settings().end; };
    f.click(f.cell(0, 0));
    const auto other = end(b);
    const bool looped = end(a) == EndMode::Loop;
    f.step("one", [&] { CHECK(f.key(Qt::Key_L)); }, [&] {
      CHECK(end(a) == (looped ? EndMode::Stop : EndMode::Loop));
      CHECK(end(b) == other);
    });
    f.key(Qt::Key_L);
    REQUIRE(end(a) != end(b));
    f.grid.presenter->selectAll();
    f.step("all", [&] { f.key(Qt::Key_L); }, [&] {
      CHECK(end(a) == EndMode::Loop);
      CHECK(end(b) == EndMode::Loop);
    });
    f.key(Qt::Key_L);
    f.step("none", [&] { f.key(Qt::Key_L); }, [&] {
      CHECK(end(a) == EndMode::Stop);
      CHECK(end(b) == EndMode::Stop);
    });
    CHECK(f.menu(f.cell(0, 0)).contains("Loop"));
  });
}

TEST_CASE("Clips are muted in the grid", "[launcher][gui][mute]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 0, "b");
    f.click(f.cell(0, 0));
    const auto heard = f.shot("heard");
    f.step("one", [&] { CHECK(f.key(Qt::Key_M)); }, [&] {
      CHECK(a.muted());
      CHECK_FALSE(b.muted());
      CHECK(f.shot("muted") != heard);
      f.mouse(QEvent::MouseMove, f.cell(0, 0));
      CHECK(f.view.toolTip().contains("Muted"));
    });

    f.key(Qt::Key_M);
    REQUIRE(a.muted());
    f.grid.presenter->selectAll();
    f.step("all, when only one is", [&] { f.key(Qt::Key_M); }, [&] {
      CHECK(a.muted());
      CHECK(b.muted());
    });
    f.key(Qt::Key_M);
    f.step("none, when all are", [&] { f.key(Qt::Key_M); }, [&] {
      CHECK(!a.muted());
      CHECK(!b.muted());
    });
    f.key(Qt::Key_M);
    f.step("all, as the current one", [&] { f.key(Qt::Key_M); }, [&] {
      CHECK(a.muted());
      CHECK(b.muted());
    });

    const auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&a, &b}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> inspector{widgets[0]};
    const auto mute = inspector->findChild<QToolButton*>("Muted");
    REQUIRE(mute);
    f.step("in the inspector", [&] { mute->click(); }, [&] {
      CHECK(a.muted());
      CHECK(b.muted());
      CHECK(mute->accessibleName() == "Muted");
    });
    CHECK(mute->accessibleName() == "On");
    CHECK(f.menu(f.cell(0, 0)).contains("Mute"));
  });
}

TEST_CASE("The help of a scene follows what plays", "[launcher][gui][help]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(0, 0, "a");
    auto& l = f.launcher;
    f.mouse(QEvent::MouseMove, f.center(Spot::LaunchScene, {-1, 0}));
    const auto before = f.view.toolTip();
    CHECK_FALSE(before.contains("stopped"));

    struct Shown final : QObject
    {
      QString tip;
      bool eventFilter(QObject*, QEvent* e) override
      {
        if(e->type() == QEvent::StatusTip)
          tip = static_cast<QStatusTipEvent*>(e)->tip();
        return false;
      }
    } shown;
    if(auto window = f.ctx.app.mainWindow)
      window->installEventFilter(&shown);

    // The scene is told to run before its clips are
    auto& itv = score::test::base_interval(f.doc);
    auto status = itv.sceneStatus();
    status.running = true;
    status.current = l.rows()[0].scene;
    itv.setSceneStatus(status);
    CHECK(f.view.toolTip().contains("stopped"));
    l.setStatus({{l.lanes()[0].id, {.playing = clip.id()}}});
    CHECK(f.view.toolTip() == before);
    if(f.ctx.app.mainWindow)
      CHECK(shown.tip == before);
    l.setStatus({});
    CHECK(f.view.toolTip().contains("stopped"));
    itv.setSceneStatus({});
    CHECK(f.view.toolTip() == before);
  });
}

TEST_CASE("The ports of a lane are in its header", "[launcher][gui][paint]")
{
  using Process::PortType;
  inFixture([](Fixture& f) {
    {
      auto& notes = f.clip(0, 0, "Notes", true);
      Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
      Clips::forwardOutlets(m, notes.content());
      m.commit();
    }
    const auto lane = f.launcher.lanes()[0].id;
    const auto& ports = f.launcher.lanePorts();
    const auto circles = [&](PortType type) {
      // Over the volume, and what stops the lane
      auto line = f.view.rect(Spot::Lane, {0, -1});
      line.setBottom(f.view.rect(Spot::Volume, {0, -1}).top());
      return score::test::port_pixels(f.view, line, type);
    };
    for(const double width : {900., 500.})
    {
      f.grid.presenter->setWidth(width, width);
      INFO("header " << f.view.rect(Spot::Lane, {0, -1}).width());
      REQUIRE(f.view.rect(Spot::Lane, {0, -1}).height() >= 40.);
      CHECK(circles(PortType::Midi) > 0);
      CHECK(circles(PortType::Texture) == 0);
      f.step("image in", [&] {
        const auto before = circles(PortType::Midi);
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            ports.makeAdd(lane, true, PortType::Texture, "Image"));
        CHECK(circles(PortType::Texture) > 0);
        CHECK(circles(PortType::Midi) == before);
      }, [&] {
        const auto s = ports.signalsOf(lane);
        CHECK(s.hasIn(PortType::Texture));
        CHECK(!s.hasOut(PortType::Texture));
        CHECK(s.hasOut(PortType::Midi));
      });
      f.mouse(QEvent::MouseMove, f.center(Spot::Lane, {0, -1}) - QPointF{20., 14.});
      CHECK(f.view.toolTip().contains("Gives: MIDI"));
      f.mouse(QEvent::MouseMove, f.cell(0, 0));
    }

    // Many types: they are shown only beside the whole name
    const auto before = f.launcher.lanes();
    auto named = before;
    named[0].name = "Vox lead";
    f.launcher.setLanes(named);
    for(auto type :
        {PortType::Audio, PortType::Message, PortType::Texture, PortType::Geometry})
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          ports.makeAdd(lane, true, type, "In"));
    CHECK(circles(PortType::Midi) == 0);
    f.grid.presenter->setWidth(900., 900.);
    CHECK(circles(PortType::Midi) > 0);
    for(int i = 0; i < 4; i++)
      f.doc.commandStack().undo();
    f.launcher.setLanes(before);

    f.grid.presenter->setHeight(110.);
    REQUIRE(f.view.rect(Spot::Lane, {0, -1}).height() < 32.);
    CHECK(circles(PortType::Midi) == 0);
  });
}

TEST_CASE("A launcher is called as it was named", "[launcher][gui][name]")
{
  inFixture([](Fixture& f) {
    Process::ProcessModel& launcher = f.launcher;
    const auto name = launcher.prettyName();
    CHECK(name == "Clip launcher");
    int told = 0;
    QObject::connect(
        &launcher, &Process::ProcessModel::prettyNameChanged, &launcher,
        [&] { told++; });
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::ChangeElementName<Process::ProcessModel>{
            launcher, QStringLiteral("Drums")});
    CHECK(launcher.prettyName() == "Drums");
    CHECK(told == 1);
    f.doc.commandStack().undo();
    CHECK(launcher.prettyName() == name);
    CHECK(told == 2);
  });
}

TEST_CASE("Clips of a launcher come and go under the mouse", "[launcher][gui][undo]")
{
  inFixture([](Fixture& f) {
    const auto a = f.clip(0, 0, "a", true).id();
    const auto b = f.clip(1, 1, "b", true).id();
    f.clip(0, 1, "c", true);
    auto& stack = f.doc.commandStack();
    const std::vector<std::pair<const char*, std::function<void()>>> edits{
        {"duplicate", [&] { f.key(Qt::Key_D, Qt::ControlModifier); }},
        {"cut", [&] { CHECK(f.grid.presenter->cut()); }},
        {"paste", [&] {
           REQUIRE(f.grid.presenter->copy());
           CHECK(f.grid.presenter->paste());
         }},
        {"remove", [&] { CHECK(f.grid.presenter->remove()); }}};
    for(const auto over : {CellIndex{0, 0}, CellIndex{1, 1}, CellIndex{0, 1}, CellIndex{1, 0}})
      for(const auto& [name, edit] : edits)
      {
        CAPTURE(over.lane, over.row, name);
        const auto saved = [&] { return score::test::save_as_json(f.doc); };
        const auto before = saved();
        const auto index = stack.currentIndex();
        const auto hover = [&](double by) {
          f.mouse(QEvent::MouseMove, f.cell(over.lane, over.row) + QPointF{by, 0.});
        };
        f.view.setFocus();
        f.ctx.selectionStack.pushNewSelection(
            {&f.launcher.clips.at(a), &f.launcher.clips.at(b)});
        QApplication::processEvents();
        hover(0.);
        edit();
        const auto after = saved();
        const auto last = stack.currentIndex();
        CHECK(last > index);
        hover(3.);
        for(int i = 0; i < 2; i++)
        {
          while(stack.currentIndex() > index)
            stack.undo();
          CHECK((saved() == before));
          hover(0.);
          while(stack.currentIndex() < last)
            stack.redo();
          CHECK((saved() == after));
          hover(3.);
        }
        while(stack.currentIndex() > index)
          stack.undo();
        f.shot("under the mouse");
      }
  });
}

TEST_CASE("What the grid looks like", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.shot("empty");
    f.doubleClick(f.cell(0, 0));
    score::test::spin(20);
    f.shot("one");
    f.doc.commandStack().undo();

    const auto wav = f.dir.filePath("Loop.wav");
    write_beats(wav);
    const char* names[]{"Kick", "Bass line", "Lead", "A long name for a pad"};
    for(int i = 0; i < 4; i++)
      for(int j = 0; j < 3; j++)
        if((i + j) % 4 != 3)
          f.clip(i, j, QString::fromUtf8(names[i]) + ' ' + QString::number(j + 1), i != 2);
    auto& l = f.launcher;
    {
      EditBuilder e{f.ctx};
      const char* lanes[]{"Drums", "Bass", "Lead", "Pads"};
      for(int i = 0; i < 4; i++)
        Launcher::changeLane(e, l, l.lanes()[i].id, [&](Lane& n) {
          n.name = lanes[i];
          n.ignoresScenes = i == 3;
          n.gain = 0.4 + 0.3 * i;
        });
      Launcher::keepPlaying(e, l, l.lanes()[1].id, l.rows()[2].scene, true);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
    }
    {
      // A sound, and one whose file is gone
      auto& c = *l.at(l.lanes()[2].id, l.rows()[0].scene);
      auto& d = *l.at(l.lanes()[2].id, l.rows()[2].scene);
      for(auto [clip, path] :
          {std::pair{&c, wav}, std::pair{&d, f.dir.filePath("gone.wav")}})
      {
        Scenario::Command::AddOnlyProcessToInterval cmd{
            clip->content(), Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(),
            path, QPointF{}};
        cmd.redo(clip->content(), f.ctx);
      }
      score::test::spin(500);
    }
    f.shot("stopped");

    const auto at = [&](int i, int j) {
      return l.at(l.lanes()[i].id, l.rows()[j].scene)->id();
    };
    using S = Launcher::LaneStatus;
    const auto ms = [](double v) { return TimeVal::fromMsecs(v); };
    l.setStatus(
        {{l.lanes()[0].id,
          {.playing = at(0, 0),
           .waiting = at(0, 1),
           .position = ms(1300),
           .length = ms(2000),
           .wait = ms(700),
           .waits = S::Start}},
         {l.lanes()[1].id,
          {.playing = at(1, 0),
           .position = ms(600),
           .length = ms(2000),
           .wait = ms(700),
           .waits = S::Stop}},
         {l.lanes()[2].id, {.playing = at(2, 0), .position = ms(1700), .length = ms(2000)}}});
    f.click(f.cell(1, 1));
    f.mouse(QEvent::MouseMove, f.cell(3, 2));
    score::test::spin(400);
    const auto playing = f.shot("playing");
    {
      // One which waits: itself only, when it blinks and as it counts
      Repaints drawn{*f.gv.viewport()};
      for(int i = 0; i < 20; i++)
      {
        l.setStatus(
            {{l.lanes()[0].id,
              {.playing = at(0, 0),
               .waiting = at(0, 1),
               .position = ms(1300 + 10 * i),
               .length = ms(2000),
               .wait = ms(700 - 10 * i),
               .waits = S::Start}},
             {l.lanes()[1].id,
              {.playing = at(1, 0),
               .position = ms(600 + 10 * i),
               .length = ms(2000),
               .wait = ms(700 - 10 * i),
               .waits = S::Stop}},
             {l.lanes()[2].id,
              {.playing = at(2, 0), .position = ms(1700), .length = ms(2000)}}});
        score::test::spin(30);
      }
      const double whole = f.view.width() * f.view.height();
      CHECK(drawn.total() < 3. * whole);
      CHECK(drawn.area() < 0.5 * whole);
      const auto cell = f.view.rect(Launcher::CellIndex{0, 1});
      CHECK(drawn.area() > 2. * cell.width() * cell.height());
    }
    {
      // Clips which go on: only how far they are is drawn again.
      const auto go = [&](double position, bool other = false) {
        Repaints drawn{*f.gv.viewport()};
        l.setStatus(
            {{l.lanes()[0].id, {.playing = other ? at(0, 1) : at(0, 0),
               .position = ms(position),
               .length = ms(2000)}},
             {l.lanes()[2].id, {.playing = at(2, 0), .position = ms(1700), .length = ms(2000)}}});
        score::test::spin(30);
        return drawn.area() / (f.view.width() * f.view.height());
      };
      go(100.);
      score::test::check_exposed_parts(f.view, 1);
      score::test::spin(400);
      const double moved = go(700.);
      CHECK(moved < 0.05);
      CHECK(moved > 0.);
      CHECK(go(700., true) > 0.9);
    }
    l.setStatus({});
    const auto stopped = f.shot("stopped-again");
    CHECK(playing != stopped);

    f.grid.presenter->setHeight(120.);
    f.shot("small");
    f.grid.presenter->setHeight(300.);
    f.grid.presenter->setWidth(420., 420.);
    f.shot("narrow");
    f.grid.presenter->setWidth(Fixture::width, Fixture::width);

    // All stopped: the scene goes on for the rest of the score
    {
      auto& itv = score::test::base_interval(f.doc);
      auto status = itv.sceneStatus();
      status.running = true;
      status.current = l.rows()[0].scene;
      itv.setSceneStatus(status);
      l.setStatus({});
      f.shot("scene-without-clips");
    }

    // Its inspector, for one clip and for several
    const auto inspect = [&](const QList<const IdentifiedObjectAbstract*>& objs,
                             const QString& name, auto&&... check) {
      auto w = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
          f.ctx, objs, nullptr);
      REQUIRE(!w.isEmpty());
      // As wide as the panel is by default, but for the editor of a comparison
      const bool compares = name == "inspector-follow";
      CHECK(w.first()->minimumSizeHint().width() <= (compares ? 240 : 230));
      w.first()->resize(230, 700);
      w.first()->show();
      score::test::spin(50);
      (check(*w.first()), ...);
      if(const auto to = qEnvironmentVariable("SCORE_LAUNCHER_SHOTS"); !to.isEmpty())
        w.first()->grab().save(to + "/" + name + ".png");
      qDeleteAll(w);
    };
    const auto& c = l.clips.at(at(0, 0));
    const auto& d = l.clips.at(at(1, 1));
    inspect({&c}, "inspector-clip");
    inspect({&l}, "inspector-launcher", [&](QWidget& w) {
      // Its lanes, after what any process has
      CHECK(ossia::any_of(w.findChildren<QLineEdit*>(), [](auto e) {
        return e->text() == "Drums";
      }));
    });
    {
      EditBuilder e{f.ctx};
      auto p = d.placement();
      p.launch.follow = {.clip = c.id(), .chance = 0.5, .loops = 2, .kind = FollowKind::Clip};
      p.launch.trigger.expression
          = State::parseExpression(QStringLiteral("{ %pad:/1/control/7% > 64 }")).value();
      p.settings.end = EndMode::Loop;
      e.place(d, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::SetClipsLaunch{e.finish()});
    }
    inspect({&d}, "inspector-follow");
    inspect({&c, &d}, "inspector-clips");
  });
}

TEST_CASE("The trigger of a clip is edited as the one of a sync", "[launcher][gui][trigger]")
{
  inFixture([](Fixture& f) {
    for(int i = 0; i < 2; i++)
      f.clip(i, 0, "Clip " + QString::number(i), false);
    auto& l = f.launcher;
    auto clips = byId(l);
    REQUIRE(clips.size() == 2);
    const auto expression = [&](int i) { return clips[i]->launch().trigger.expression; };
    const auto parsed
        = [](const char* t) { return State::parseExpression(QString::fromUtf8(t)).value(); };

    auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {clips[0], clips[1]}, nullptr);
    REQUIRE(!ws.isEmpty());
    auto& w = *ws.first();
    w.resize(230, 700);
    w.show();
    score::test::spin(50);
    const auto shot = [&](const char* name) {
      score::test::spin(50);
      if(const auto to = qEnvironmentVariable("SCORE_LAUNCHER_SHOTS"); !to.isEmpty())
        w.grab().save(to + "/" + name + ".png");
    };

    auto trigger = w.findChild<Scenario::ExpressionSection*>("TriggerSection");
    REQUIRE(trigger);
    auto enable = trigger->findChild<QCheckBox*>("ExpressionEnabled");
    REQUIRE(enable);
    auto state = trigger->findChild<QLabel*>("TriggerState");
    REQUIRE(state);
    auto editor = trigger->findChild<Scenario::ExpressionEditorWidget*>();
    REQUIRE(enable);
    REQUIRE(editor);
    CHECK_FALSE(enable->isChecked());
    CHECK(state->text() == "Off");
    CHECK_FALSE(editor->isVisible());
    shot("trigger-none");

    // From the header too, for all of them
    {
      auto button = w.findChild<QToolButton*>("TriggerButton");
      REQUIRE(button);
      CHECK_FALSE(button->isChecked());
      // They have no condition in common
      CHECK_FALSE(w.findChild<QToolButton*>("ConditionButton"));
      auto& stack = f.doc.commandStack();
      const auto steps = stack.currentIndex();
      button->click();
      score::test::spin(20);
      CHECK(button->isChecked());
      CHECK(enable->isChecked());
      CHECK(stack.currentIndex() == steps + 1);
      for(int i : {0, 1})
        CHECK_FALSE(clips[i]->launch().trigger.empty());

      // Only one of them has a trigger: the click gives it to both
      {
        EditBuilder e{f.ctx};
        auto p = clips[0]->placement();
        p.launch.trigger = {};
        e.place(*clips[0], p);
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            new Command::SetClipsLaunch{e.finish()});
      }
      score::test::spin(20);
      CHECK(enable->checkState() == Qt::PartiallyChecked);
      CHECK_FALSE(button->isChecked());
      button->click();
      score::test::spin(20);
      CHECK(button->isChecked());
      for(int i : {0, 1})
        CHECK_FALSE(clips[i]->launch().trigger.empty());
      while(stack.currentIndex() > steps)
        stack.undo();
      score::test::spin(20);
      CHECK_FALSE(button->isChecked());
      CHECK_FALSE(enable->isChecked());

      const auto one = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
          f.ctx, {clips[0]}, nullptr);
      REQUIRE(!one.isEmpty());
      CHECK(one.first()->findChild<QToolButton*>("TriggerButton"));
      CHECK(one.first()->findChild<QToolButton*>("ConditionButton"));
      qDeleteAll(one);
    }

    enable->click();
    score::test::spin(20);
    CHECK(enable->isChecked());
    CHECK(state->text() == "Armed");
    CHECK(editor->isVisible());
    for(int i : {0, 1})
      CHECK_FALSE(clips[i]->launch().trigger.empty());
    shot("trigger-enabled");

    // An address of the explorer
    QMimeData mime;
    const State::MessageList messages{State::Message{
        State::parseAddressAccessor(QStringLiteral("keys:/1/on/36")).value(), ossia::value{0}}};
    Mime<State::MessageList>::Serializer{mime}.serialize(messages);
    QDragEnterEvent enter{QPoint{5, 5}, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(trigger, &enter);
    REQUIRE(enter.isAccepted());
    QDropEvent drop{QPointF{5, 5}, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(trigger, &drop);
    score::test::spin(20);
    for(int i : {0, 1})
      CHECK(expression(i) == parsed("{ %keys:/1/on/36% impulse }"));
    shot("trigger-dropped");
    f.doc.commandStack().undo();
    score::test::spin(20);
    CHECK(expression(0) != parsed("{ %keys:/1/on/36% impulse }"));
    f.doc.commandStack().redo();
    score::test::spin(20);

    // The release is there for a gate
    const auto release = w.findChild<Scenario::ExpressionSection*>("ReleaseSection");
    REQUIRE(release);
    CHECK_FALSE(release->isVisible());
    {
      EditBuilder e{f.ctx};
      for(auto c : clips)
      {
        auto p = c->placement();
        p.launch.mode = LaunchMode::Gate;
        e.place(*c, p);
      }
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::SetClipsLaunch{e.finish()});
    }
    score::test::spin(20);
    CHECK(release->isVisible());
    release->findChild<QCheckBox*>("ExpressionEnabled")->click();
    score::test::spin(20);
    QMimeData offMime;
    Mime<State::MessageList>::Serializer{offMime}.serialize(State::MessageList{State::Message{
        State::parseAddressAccessor(QStringLiteral("keys:/1/off/36")).value(), ossia::value{0}}});
    QDragEnterEvent offEnter{QPoint{5, 5}, Qt::CopyAction, &offMime, Qt::LeftButton, {}};
    QApplication::sendEvent(release, &offEnter);
    QDropEvent offDrop{QPointF{5, 5}, Qt::CopyAction, &offMime, Qt::LeftButton, {}};
    QApplication::sendEvent(release, &offDrop);
    score::test::spin(20);
    for(int i : {0, 1})
    {
      CHECK(clips[i]->launch().release.expression == parsed("{ %keys:/1/off/36% impulse }"));
      CHECK(expression(i) == parsed("{ %keys:/1/on/36% impulse }"));
    }
    shot("trigger-release");

    // The menu which is in the inspector of a sync
    const auto actions = trigger->findChildren<QAction*>();
    auto it = ossia::find_if(actions, [](QAction* a) { return a->text().contains("isable"); });
    REQUIRE(it != actions.end());
    (*it)->trigger();
    score::test::spin(20);
    CHECK(expression(0).childCount() == 0);
    CHECK_FALSE(enable->isChecked());

    // A script can give more terms than the editor adds
    for(int i : {0, 1})
    {
      EditBuilder e{f.ctx};
      auto p = clips[i]->placement();
      p.launch.trigger.expression
          = parsed("{ { { %a:/b% > 1 } and { %a:/c% > 2 } } and { %a:/d% > 3 } }");
      e.place(*clips[i], p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::SetClipsLaunch{e.finish()});
      score::test::spin(20);
      CHECK(editor->isVisible() == (i == 1));
      CHECK((state->text() == "Mixed") == (i == 0));
      CHECK(enable->checkState() == (i == 0 ? Qt::PartiallyChecked : Qt::Checked));
    }
    CHECK(editor->expression() == expression(0));
    shot("trigger-three");
    qDeleteAll(ws);
  });
}

TEST_CASE(
    "An address dropped on a clip or a scene is its trigger",
    "[launcher][gui][trigger][drop]")
{
  inFixture([](Fixture& f) {
    using enum Scenario::TriggerLook;
    f.launcher.setExecuting(false);
    score::test::OscExplorer osc{f.ctx};
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 1, "b");
    auto& itv = score::test::base_interval(f.doc);
    REQUIRE(itv.scenes()->scenes.size() == 2);
    const auto scene = [&](int i) { return itv.scenes()->scenes[i].trigger; };
    const auto clip = [](const LauncherClip& c) { return c.launch().trigger.expression; };
    const auto parsed
        = [](const char* t) { return State::parseExpression(QString::fromUtf8(t)).value(); };
    const auto at = [&](QPointF pos) { return f.gv.mapFromScene(f.view.mapToScene(pos)); };
    const auto over = [&](const QMimeData& mime, QPointF pos) {
      QDragEnterEvent enter{at(pos), Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &enter);
      QDragMoveEvent move{at(pos), Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &move);
    };
    const auto drop = [&](const QMimeData& mime, QPointF pos) {
      over(mime, pos);
      QDropEvent ev{at(pos), Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &ev);
      score::test::spin(20);
    };
    const QPointF first = f.center(Spot::Scene, {-1, 0});
    const QPointF second = f.center(Spot::Scene, {-1, 1});
    const auto pad = osc.drag({{"pad"}});
    const auto note = osc.drag({{"1", "on", "36"}});
    const auto launch = f.center(Spot::LaunchScene, {-1, 1});
    const auto cell = CellIndex{0, 0};

    CHECK(f.view.trigger(cell) == None);
    CHECK(f.view.trigger({-1, 0}) == None);
    f.step("a scene", [&] { drop(*pad, first); }, [&] {
      CHECK(scene(0) == parsed("{ %dev:/pad% > 5 }"));
      CHECK_FALSE(scene(1).hasChildren());
      CHECK(itv.scenes()->scenes[0].messages.empty());
      CHECK(f.launcher.clips.size() == 2);
      CHECK(f.view.trigger({-1, 0}) == Set);
      CHECK(f.view.ghosts().empty());
    });
    CHECK(f.view.trigger({-1, 0}) == None);
    f.step("its button", [&] { drop(*note, launch); }, [&] {
      CHECK(scene(1) == parsed("{ %dev:/1/on/36% impulse }"));
    });
    f.step("a clip", [&] { drop(*pad, f.cell(0, 0)); }, [&] {
      CHECK(clip(a) == parsed("{ %dev:/pad% > 5 }"));
      CHECK_FALSE(clip(b).hasChildren());
      CHECK_FALSE(scene(0).hasChildren());
      CHECK(f.launcher.clips.size() == 2);
      CHECK(f.view.trigger(cell) == Set);
    });

    // What is under the mouse is shown
    over(*pad, f.cell(1, 1));
    CHECK(f.view.ghosts() == std::vector<CellIndex>{{1, 1}});
    over(*pad, second);
    CHECK(f.view.ghosts() == std::vector<CellIndex>{{-1, 1}});
    QDragLeaveEvent leave;
    QApplication::sendEvent(f.gv.viewport(), &leave);
    QApplication::processEvents();
    CHECK(f.view.ghosts().empty());

    // The one before is replaced
    drop(*pad, first);
    drop(*pad, f.cell(0, 0));
    f.step("again on a scene", [&] { drop(*note, first); }, [&] {
      CHECK(scene(0) == parsed("{ %dev:/1/on/36% impulse }"));
    });
    f.step("again on a clip", [&] { drop(*note, f.cell(0, 0)); }, [&] {
      CHECK(clip(a) == parsed("{ %dev:/1/on/36% impulse }"));
    });
    {
      const int index = f.doc.commandStack().currentIndex();
      drop(*pad, first);
      drop(*pad, f.cell(0, 0));
      CHECK(f.doc.commandStack().currentIndex() == index);
    }

    // A message goes in what the scene sends
    QMimeData message;
    Mime<State::MessageList>::Serializer{message}.serialize(
        {{State::parseAddressAccessor("dev:/count").value(), 4}});
    f.step("a message", [&] { drop(message, first); }, [&] {
      REQUIRE(itv.scenes()->scenes[0].messages.size() == 1);
      CHECK(itv.scenes()->scenes[0].messages[0].value == ossia::value{4});
      CHECK(scene(0) == parsed("{ %dev:/pad% > 5 }"));
      CHECK(f.launcher.clips.size() == 2);
    });

    // While it plays
    const auto grid = [&](const char* name) {
      const auto img = f.shot(name);
      const auto r = f.view.mapToItem(&f.root, f.view.triggerRect(cell)).boundingRect();
      const double s = double(img.width()) / f.root.rect().width();
      return img.copy(QRectF{r.topLeft() * s, r.size() * s}.toAlignedRect());
    };
    const auto states = [&](Process::TriggerState s) {
      f.launcher.setTriggerStates({{a.id().val(), s}});
      itv.setTriggerStates({{itv.scenes()->scenes[0].id.val(), s}});
      QApplication::processEvents();
    };
    std::vector<QImage> looks{grid("triggers-set")};
    for(auto [state, look, name] :
        {std::tuple{Process::TriggerState::Armed, Armed, "triggers-armed"},
         {Process::TriggerState::Fired, Fired, "triggers-fired"},
         {Process::TriggerState::Broken, Broken, "triggers-broken"}})
    {
      states(state);
      CHECK(f.view.trigger(cell) == look);
      CHECK(f.view.trigger({-1, 0}) == look);
      CHECK(f.view.trigger({1, 1}) == None);
      const auto img = grid(name);
      for(const auto& other : looks)
        CHECK(img != other);
      looks.push_back(img);
    }

    // Painted when it changes, where it changes
    f.launcher.setExecuting(true);
    score::test::spin(50);
    {
      Repaints r{*f.gv.viewport()};
      states(Process::TriggerState::Broken);
      f.view.showTriggers();
      score::test::spin(50);
      CHECK(r.area() == 0.);
    }
    {
      Repaints r{*f.gv.viewport()};
      states(Process::TriggerState::Armed);
      score::test::spin(50);
      CHECK(r.area() > 0.);
      CHECK(r.area() < 2000.);
    }
    f.launcher.setExecuting(false);
    f.launcher.setTriggerStates({});
    itv.setTriggerStates({});

    // The device goes and comes back
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Explorer::Command::Remove{osc.devices, osc.node({})});
    score::test::wait_until([&] { return f.view.trigger(cell) == Broken; }, 3000);
    CHECK(f.view.trigger(cell) == Broken);
    CHECK(f.view.trigger({-1, 0}) == Broken);
    f.doc.commandStack().undo();
    score::test::wait_until([&] { return f.view.trigger(cell) == Set; }, 3000);
    CHECK(f.view.trigger(cell) == Set);
    CHECK(f.view.trigger({-1, 0}) == Set);

    CHECK(f.menu(first).contains(QObject::tr("Remove the trigger")));
    CHECK(f.menu(first).contains(QObject::tr("Disable trigger")));
    CHECK(f.menu(first).contains(QObject::tr("Play (Messages)")));
    CHECK_FALSE(f.menu(second).contains(QObject::tr("Remove the trigger")));
    CHECK(f.menu(f.cell(0, 0)).contains(QObject::tr("Remove the trigger")));
  });
}

TEST_CASE("Cost of a launcher with many clips", "[.benchmark][launcher][gui]")
{
  inFixture([](Fixture& f) {
    constexpr int lanes = 20, rows = 50;
    {
      Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
      Launcher::Grid g{m, f.launcher};
      for(int j = 0; j < rows; j++)
        for(int i = 0; i < lanes; i++)
        {
          const auto [lane, scene] = g.cell({i, j});
          g.edit.create(f.launcher, lane, scene, TimeVal::fromMsecs(2000.));
        }
      m.submit(new Command::AddClips{g.edit.finish()});
      m.commit();
    }
    REQUIRE(f.launcher.clips.size() == lanes * rows);
    {
      EditBuilder e{f.ctx};
      for(int i = 0; i < 1000; i++)
        e.create(f.track, TimeVal::fromMsecs(i * 5000.), TimeVal::fromMsecs(4000.));
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{e.finish()});
    }
    // As many items as a score of a decent size
    for(int i = 0; i < 5000; i++)
      f.scene.addRect(QRectF{i * 2., 1000., 1., 1.});

    const auto cost = [](const char* what, int times, auto&& run) {
      QElapsedTimer t;
      t.start();
      for(int i = 0; i < times; i++)
        run(i);
      std::printf("BENCH %s: %.3f ms\n", what, t.nsecsElapsed() / (times * 1e6));
      std::fflush(stdout);
    };
    const auto send = [&](QEvent::Type t, QPointF pos) {
      const QPointF at = f.gv.mapFromScene(f.view.mapToScene(pos));
      QMouseEvent ev{
          t, at, at, t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
          t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &ev);
    };
    const auto drag = [&](const char* what, QPointF from, QPointF to) {
      send(QEvent::MouseButtonPress, from);
      send(QEvent::MouseMove, from + QPointF{8., 8.});
      cost(what, 20, [&](int i) { send(QEvent::MouseMove, to + QPointF{i * 1., 0.}); });
      CHECK(f.scene.mouseGrabberItem());
      f.grid.presenter->deselectAll();
      f.below.presenter->deselectAll();
      send(QEvent::MouseButtonRelease, to);
      QApplication::processEvents();
    };

    f.click(f.cell(0, 0));
    drag("launcher, a move of one clip", f.cell(0, 0), f.cell(2, 1));
    f.grid.presenter->selectAll();
    drag("launcher, a move of 1000 clips", f.cell(0, 0), f.cell(2, 1));
    cost("launcher, selecting with shift", 20, [&](int) {
      f.grid.presenter->selectAll();
      f.key(Qt::Key_Down, Qt::ShiftModifier);
    });
    f.grid.presenter->selectAll();
    cost("launcher, copy of 1000 clips", 2, [&](int) { f.grid.presenter->copy(); });

    auto& l = f.launcher;
    cost("launcher, a status", 200, [&](int n) {
      std::vector<std::pair<Id<Lane>, Launcher::LaneStatus>> s;
      for(int i = 0; i < lanes; i++)
        s.emplace_back(
            l.lanes()[i].id,
            Launcher::LaneStatus{
                .playing = l.at(l.lanes()[i].id, l.rows()[2].scene)->id(),
                .position = TimeVal::fromMsecs(n * 10.),
                .length = TimeVal::fromMsecs(2000.)});
      l.setStatus(std::move(s));
    });
    f.grid.presenter->setHeight(1400.);
    f.grid.presenter->setWidth(3800., 3800.);
    QImage img{3800, 1400, QImage::Format_ARGB32_Premultiplied};
    const auto paint = [&](int) {
      QPainter p{&img};
      f.scene.render(&p, QRectF{img.rect()}, QRectF{0., 0., 3800., 1400.});
    };
    cost("launcher, painting 1000 clips", 10, paint);
    f.grid.presenter->selectAll();
    f.grid.presenter->remove();
    cost("launcher, painting 1000 empty cells", 10, paint);
    f.doc.commandStack().undo();
    f.grid.presenter->setHeight(Fixture::height);
    f.grid.presenter->setWidth(Fixture::width, Fixture::width);

    const auto track = [&](double x) {
      return f.below.view->mapToItem(&f.view, QPointF{x, 50.});
    };
    // Shift is not held anymore.
    f.key(Qt::Key_F12);
    // The parts at the ends of a clip which is selected do something else.
    f.below.presenter->selectAll();
    const auto& shown = static_cast<const Track::View&>(*f.below.view);
    double x = 0.;
    while(shown.hit({x, 50.}).part != Track::Part::Body)
      REQUIRE(++x < Fixture::width);
    const QPointF from = track(x), to = track(x + 40.);
    const auto one = [&] {
      score::SelectionDispatcher{f.ctx.selectionStack}.select(*shown.hit({x, 50.}).clip);
      REQUIRE(f.ctx.selectionStack.currentSelection().size() == 1);
    };
    one();
    drag("track, a move of one clip", from, to);
    one();
    drag("track, a move of one clip over a launcher", from, f.cell(2, 1));
    f.below.presenter->selectAll();
    drag("track, a move of 1000 clips", from, to);
    f.below.presenter->selectAll();
    drag("track, a move of 1000 clips over a launcher", from, f.cell(2, 1));
  });
}

namespace
{
QImage drawn(Fixture& f, const QRectF& r)
{
  QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::black);
  QPainter p{&img};
  f.scene.render(&p, QRectF{img.rect()}, f.view.mapRectToScene(r));
  return img;
}

//! Whether there is the blue border of what is selected around it
bool bordered(Fixture& f, const QRectF& r)
{
  const auto img = drawn(f, r);
  const auto blue = score::Skin::instance().Base2.main.brush.color().rgb();
  int count = 0;
  for(int y = 0; y < img.height(); y++)
    for(int x = 0; x < img.width(); x++)
      count += img.pixel(x, y) == blue;
  return count > r.width() + r.height();
}

void processMime(Fixture& f, const QString& kind, QMimeData& mime)
{
  const auto& all = f.ctx.app.interfaces<Process::ProcessFactoryList>();
  const auto it
      = ossia::find_if(all, [&](const auto& p) { return p.prettyName() == kind; });
  if(it == all.end())
    SKIP("no such process: " << kind.toStdString());
  Mime<Process::ProcessData>::Serializer{mime}.serialize(
      {it->concreteKey(), kind, it->customConstructionData()});
}

void dropProcess(Fixture& f, const QString& kind, QPointF pos)
{
  QMimeData mime;
  processMime(f, kind, mime);
  const QPoint at = f.gv.mapFromScene(f.view.mapToScene(pos));
  QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
  QApplication::sendEvent(f.gv.viewport(), &enter);
  QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
  QApplication::sendEvent(f.gv.viewport(), &move);
  QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
  QApplication::sendEvent(f.gv.viewport(), &ev);
  score::test::spin(30);
}
}

TEST_CASE("The header of a scene or of a lane stays selected", "[launcher][gui][selection]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(1, 0, "a");
    f.clip(0, 2, "b");
    const bool lane = GENERATE(false, true);
    CAPTURE(lane);
    // Of the scene, there is no clip
    const CellIndex at = lane ? CellIndex{0, -1} : CellIndex{-1, 1};
    const auto pos = lane ? f.view.rect(at).topLeft() + QPointF{40., 8.}
                          : f.center(Spot::Scene, at);
    const CellIndex other = lane ? CellIndex{1, -1} : CellIndex{-1, 0};
    const auto blue = score::Skin::instance().Base2.color().rgb();
    // The empty scene's own two-pixel stripe is the selection colour.
    // Check the three other edges independently, even without keyboard focus.
    const auto outline = [&](CellIndex header, bool selected) {
      CAPTURE(header.lane, header.row, selected);
      const auto r = f.view.rect(header);
      const auto img = drawn(
          f, lane ? r.adjusted(0., 1., -1., -1.) : r.adjusted(1., 0., -1., -1.));
      const int w = img.width(), h = img.height();
      REQUIRE(w > 2);
      REQUIRE(h > 3);
      int top = 0, left = 0, right = 0;
      for(int x = 0; x < w; x++)
        top += img.pixel(x, 0) == blue;
      for(int y = 1; y < h - 2; y++)
      {
        left += img.pixel(0, y) == blue;
        right += img.pixel(w - 1, y) == blue;
      }
      CHECK(top == (selected ? w : 0));
      CHECK(left == (selected ? h - 3 : 0));
      CHECK(right == (selected ? h - 3 : 0));
      if(!lane && header == at)
      {
        CHECK(img.pixel(w / 2, h - 1) == blue);
        CHECK(img.pixel(w / 2, h - 2) == blue);
      }
    };
    const auto check = [&](CellIndex selected) {
      CHECK(f.view.cursorCell().value_or(CellIndex{}) == selected);
      const auto& selection = f.ctx.selectionStack.currentSelection();
      const bool occupied = !lane && selected == other;
      CHECK(selection.contains(&clip) == occupied);
      CHECK(selection.contains(&f.launcher) == (selected != CellIndex{} && !occupied));
      if(selected != CellIndex{})
        CHECK(selection.size() == 1);
      outline(at, selected == at);
      outline(other, selected == other);
    };
    check({});
    f.click(pos);
    check(at);

    // Its menu, and what it is about
    f.mouse(QEvent::MouseButtonPress, pos, {}, Qt::RightButton);
    check(at);
    f.mouse(QEvent::MouseButtonRelease, pos, {}, Qt::RightButton);
    check(at);
    REQUIRE(f.view.hasFocus());
    f.view.clearFocus();
    REQUIRE_FALSE(f.view.hasFocus());
    check(at);
    f.shot(lane ? "selected-lane" : "selected-scene");

    // Another one is selected by its menu
    const auto there = lane ? f.view.rect(other).topLeft() + QPointF{40., 8.}
                            : f.center(Spot::Scene, other);
    f.mouse(QEvent::MouseButtonPress, there, {}, Qt::RightButton);
    check(other);
    f.mouse(QEvent::MouseButtonRelease, there, {}, Qt::RightButton);
    check(other);

    // Something else is selected
    score::SelectionDispatcher{f.ctx.selectionStack}.select(f.track);
    score::test::spin(20);
    CHECK(f.ctx.selectionStack.currentSelection().contains(&f.track));
    check({});
  });
}

TEST_CASE("A name is typed in its scene or its lane while the grid scrolls", "[launcher][gui][keys]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(11, 19, "b");
    const bool lane = GENERATE(false, true);
    CAPTURE(lane);
    const CellIndex at = lane ? CellIndex{0, -1} : CellIndex{-1, 0};
    f.view.scrollBy({-10000., -10000.});
    f.click(lane ? f.view.rect(at).topLeft() + QPointF{40., 8.} : f.center(Spot::Scene, at));
    f.key(Qt::Key_F2);
    const auto editor = f.view.editor();
    REQUIRE(editor);
    const auto inPlace = [&] {
      return (editor->place().center() - f.view.nameRect(at).center()).manhattanLength()
             < 1.;
    };
    CHECK(inPlace());
    f.view.scrollBy(lane ? QPointF{0., 10.} : QPointF{10., 0.});
    CHECK(f.view.nameRect(at).left() < 200.);
    const auto visible = editor->place();
    CHECK(visible.width() < 200.);
    if(lane)
      CHECK(visible.top() == f.view.rect({-1, -1}).bottom());
    else
      CHECK(visible.right() == Catch::Approx(f.view.nameRect(at).right()));

    // Out of sight, then back
    f.view.scrollBy({5000., 5000.});
    CHECK(editor->place().isEmpty());
    f.view.scrollBy({-5000., -5000.});
    CHECK_FALSE(editor->place().isEmpty());
    CHECK(inPlace());
    f.type("Typed");
    CHECK((lane ? f.launcher.lanes()[0].name : f.launcher.rows()[0].name) == "Typed");
  });
}

TEST_CASE("The scroll bar of the lanes is at their left", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    CHECK(f.view.rect({0, -1}).left() == 0.);
    f.clip(11, 1, "b");
    CHECK(f.view.rect({0, -1}).left() > 2.);
    CHECK(f.view.rect({0, 0}).left() == f.view.rect({0, -1}).right());
    const auto gray = score::Skin::instance().Gray.main.brush.color().rgb();
    const auto img = drawn(f, f.view.boundingRect());
    const int y = int(f.view.rect({-1, -1}).bottom()) + 4;
    CHECK(img.pixel(3, y) == gray);
    for(int x = 6; x < int(f.view.rect({0, 0}).left()) + 1; x++)
      CHECK(img.pixel(x, y) != gray);
    f.shot("scroll-bar");
    score::test::check_exposed_parts(f.view);
  });
}

TEST_CASE("In a node, all the grid is visible", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    const auto [lanes, scenes] = GENERATE(
        std::pair{3, 4}, std::pair{4, 12}, std::pair{30, 12}, std::pair{30, 40});
    CAPTURE(lanes, scenes);
    for(int i = 0; i < std::min(lanes, scenes); i++)
      f.clip(i, i, "clip");
    auto& last = f.clip(lanes - 1, scenes - 1, "last");
    f.view.setFitted(true);
    f.view.setWidth(200.);
    f.view.setHeight(220.);
    const auto cell = f.view.rect({lanes - 1, scenes - 1});
    CHECK(cell.width() >= 1.);
    CHECK(cell.height() >= 1.);
    CHECK(f.view.rect(Spot::AddScene).right() <= 200.);
    CHECK(f.view.rect({lanes, -1}).bottom() <= 220.);
    f.view.scrollBy({1000., 1000.});
    CHECK(f.view.rect({lanes - 1, scenes - 1}) == cell);
    CHECK(f.view.hit(cell.center()).clip == &last);
    f.shot(QStringLiteral("fitted-%1x%2").arg(lanes).arg(scenes));
    score::test::check_exposed_parts(f.view);
  });
}

TEST_CASE("The button of a low clip is in the middle of its height", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    for(int i = 0; i < 4; i++)
      f.clip(i, i, "clip");
    f.view.setFitted(true);
    f.view.setWidth(240.);
    int low = 0;
    for(double height = 80.; height < 150.; height += 3.)
    {
      f.view.setHeight(height);
      const auto cell = f.view.rect({1, 1}).adjusted(1., 1., -1., -1.);
      if(cell.height() < 12. || cell.height() >= 20.)
        continue;
      low++;
      const auto img = drawn(f, cell);
      const auto ground = img.pixelColor(img.width() - 2, 1);
      const auto off = Process::iconColor(Process::IconState::Off, ground);
      int top = img.height(), bottom = -1, solid = 0;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < std::min(18, img.width()); x++)
        {
          const auto pixel = img.pixelColor(x, y);
          solid += pixel.rgb() == off.rgb();
          if(std::abs(pixel.lightness() - ground.lightness()) > 60)
          {
            top = std::min(top, y);
            bottom = std::max(bottom, y);
          }
        }
      CAPTURE(height, cell.height(), top, bottom);
      CHECK(f.view.hit(cell.topLeft() + QPointF{10., cell.height() / 2.}).spot
            == Spot::LaunchClip);
      CHECK(solid > 10);
      CHECK(bottom - top >= 6);
      CHECK(top >= 1);
      CHECK(std::abs(top + bottom + 1 - img.height()) <= 2);
    }
    CHECK(low > 0);
  });
}

TEST_CASE("A new launcher has lanes and scenes", "[launcher][gui][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto& stack = doc->commandStack();
    const auto add = [&] {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      auto p = m.createProcessInNewSlot(
          itv, Process::ProcessData{Metadata<ConcreteKey_k, Launcher::Model>::get(), {}, {}});
      m.commit();
      return safe_cast<Launcher::Model*>(p);
    };
    const auto before = score::test::save_as_json(*doc);
    const auto index = stack.currentIndex();
    auto one = add();
    CHECK(stack.currentIndex() == index + 1);
    CHECK(one->lanes().size() == 2);
    REQUIRE(one->rows().size() == 2);
    CHECK(
        itv.sceneMarkers()
        == std::vector<Process::SceneMarker>{{TimeVal::zero(), one->rows()[0].scene}});
    const auto after = score::test::save_as_json(*doc);
    stack.undo();
    CHECK(score::test::save_as_json(*doc) == before);
    stack.redo();
    CHECK(score::test::save_as_json(*doc) == after);
    // Made again
    one = nullptr;
    for(auto& p : itv.processes)
      if(auto launcher = qobject_cast<Launcher::Model*>(&p))
        one = launcher;
    REQUIRE(one);

    // The scenes that there are stay as they are, and none is placed
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveSceneMarker{itv, TimeVal::zero()});
    auto two = add();
    CHECK(two->lanes().size() == 2);
    CHECK(itv.scenes()->scenes.size() == 2);
    CHECK(itv.sceneMarkers().empty());
  });
}

TEST_CASE("A new launcher leaves the scene that is at the start of the interval", "[launcher][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        Scenario::Command::AddScene::inTime(itv, "Intro").release());
    REQUIRE(itv.sceneMarkers().size() == 1);

    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    m.createProcessInNewSlot(
        itv, Process::ProcessData{Metadata<ConcreteKey_k, Launcher::Model>::get(), {}, {}});
    m.commit();
    CHECK(itv.scenes()->scenes.size() == 1);
    CHECK(itv.sceneMarkers().size() == 1);
  });
}

TEST_CASE("Each lane that plays a sound has its port", "[launcher][gui][ports]")
{
  inFixture([](Fixture& f) {
    constexpr int count = 30;
    f.clip(0, 0, "a");
    for(int i = 1; i < count; i++)
    {
      EditBuilder e{f.ctx};
      Launcher::addLane(e, f.launcher);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::EditLanes{e.finish()});
    }
    CHECK(f.launcher.lanePorts().outlets().empty());
    for(int i = 0; i < count; i++)
    {
      f.view.showCell({i, 0});
      dropProcess(f, "Gain", f.cell(i, 0));
    }
    const auto all = [](const Launcher::Model& l) {
      int res = 0;
      for(const auto& lane : l.lanes())
        res += l.lanePorts().find(lane.id, Process::PortType::Audio) != nullptr;
      return res;
    };
    CHECK(all(f.launcher) == count);
    auto copy = score::test::reload_via_json(f.pctx.app, f.doc);
    REQUIRE(copy);
    for(auto& p : score::test::base_interval(*copy).processes)
      if(auto l = qobject_cast<Launcher::Model*>(&p))
        CHECK(all(*l) == count);
  });
}

TEST_CASE("A click on the sign of a port selects it", "[launcher][gui][ports][selection]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    REQUIRE(f.launcher.lanes().size() == 1);
    const auto id = f.launcher.lanes()[0].id;
    const auto outlet = f.launcher.lanePorts().find(id, Process::PortType::Audio);
    REQUIRE(outlet);
    const auto inlets = f.launcher.lanePorts().inletsOf(id);
    REQUIRE(!inlets.empty());
    const auto header = f.view.rect({0, -1});
    std::vector<const Process::Port*> found;
    for(double x = header.left(); x < header.right(); x += 1.)
      if(const auto h = f.view.hit({x, header.top() + 13.}); h.spot == Spot::LanePort)
        if(found.empty() || found.back() != h.port)
        {
          found.push_back(h.port);
          const auto index = f.doc.commandStack().currentIndex();
          f.click({x + 1., header.top() + 13.});
          CHECK(h.port->selection.get());
          CHECK(f.ctx.selectionStack.currentSelection().size() == 1);
          CHECK(f.doc.commandStack().currentIndex() == index);
        }
    CHECK(found == std::vector<const Process::Port*>{inlets.front(), outlet});
    f.shot("ports");
  });
}

TEST_CASE("A process dropped on the header of a lane goes after it", "[launcher][gui][drop][undo]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    f.clip(1, 0, "nothing");
    auto& itv = score::test::base_interval(f.doc);
    const auto audio = Process::PortType::Audio;
    const auto outlet
        = f.launcher.lanePorts().find(f.launcher.lanes()[0].id, audio);
    REQUIRE(outlet);
    const auto header = [&](int lane) {
      return f.view.rect({lane, -1}).topLeft() + QPointF{30., 8.};
    };
    const auto processes = [&] { return itv.processes.size(); };
    const auto newest = [&]() -> Process::ProcessModel& {
      const auto sel = f.ctx.selectionStack.currentSelection();
      REQUIRE(sel.size() == 1);
      auto p = qobject_cast<const Process::ProcessModel*>(sel.at(0).data());
      REQUIRE(p);
      return const_cast<Process::ProcessModel&>(*p);
    };
    const auto goesTo = [&](const Process::Outlet& from) {
      std::vector<const QObject*> res;
      for(const auto& c : from.cables())
        res.push_back(c.find(f.ctx).sink().find(f.ctx).parent());
      return res;
    };
    using To = std::vector<const QObject*>;

    dropProcess(f, "Gain", header(0));
    auto& first = newest();
    REQUIRE(first.parent() == &itv);
    CHECK(f.launcher.clips.size() == 2);
    CHECK(goesTo(*outlet) == To{&first});

    const auto count = processes();
    const auto step = [&](const auto& gesture, const auto& check) {
      auto& stack = f.doc.commandStack();
      const auto index = stack.currentIndex();
      gesture();
      CHECK(stack.currentIndex() == index + 1);
      check();
      stack.undo();
      CHECK(processes() == count);
      CHECK(goesTo(*outlet) == To{&first});
      stack.redo();
      CHECK(processes() == count + 1);
      stack.undo();
    };
    step([&] { dropProcess(f, "Gain", header(0)); }, [&] {
      auto& second = newest();
      CHECK(processes() == count + 1);
      CHECK(goesTo(*outlet) == To{&second});
      CHECK(goesTo(*Scenario::firstOutletOfType(second, audio)) == To{&first});
    });
    step([&] { dropProcess(f, "Gain", header(1)); }, [&] {
      CHECK(processes() == count + 1);
      CHECK(newest().parent() == &itv);
      CHECK(goesTo(*outlet) == To{&first});
      CHECK(newest().inlets().front()->cables().empty());
    });
  });
}

TEST_CASE("A clip of a launcher opens as those of a track", "[launcher][gui][fullview]")
{
  inFixture([](Fixture& f) {
    using Part = ClipRow::Part;
    auto& c = f.clip(0, 0, "Sound");
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      m.createProcessInNewSlot(
          c.content(), Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(f.doc);
    // Again too: the view is already where it was
    ClipRow* row{};
    for(int i = 0; i < 2; i++)
    {
      pres.setDisplayedInterval(Scenario::closestParentInterval(&f.launcher));
      score::test::spin(200);
      pres.setDisplayedInterval(&c.content());
      score::test::spin(200);
      row = dynamic_cast<ClipRow*>(
          dynamic_cast<Scenario::FullViewIntervalPresenter&>(
              *pres.displayedIntervalPresenter())
              .playedRow());
      REQUIRE(row);
      // In the ruler: under it is the row of the scenes
      CHECK(row->y() == -2. - ClipRow::Height);
    }
    for(const auto part : {Part::Start, Part::End, Part::Loop})
      CHECK_FALSE(row->marked(part));

    // It fades out once it is stopped: not at the end of a loop
    auto s = c.clip().settings();
    s.setFadeIn(TimeVal::fromMsecs(500.));
    s.setFadeOut(TimeVal::fromMsecs(500.));
    c.clip().setSettings(s);
    const auto& over = row->overSlots();
    const auto line = over.line();
    CHECK(line.gain(line.area().right() - 1.) == 1.);
    CHECK(line.gain(line.area().left() + 1.) < 0.1);
    CHECK(over.pick(*line.point(FadePoint::In), false) == FadePoint::In);
    CHECK(over.pick(*line.point(FadePoint::Out), false) == FadePoint::None);

    auto& stack = f.doc.commandStack();
    const auto index = stack.currentIndex();
    QKeyEvent press{QEvent::KeyPress, Qt::Key_L, Qt::NoModifier};
    QApplication::sendEvent(&pres.view().view(), &press);
    CHECK(c.clip().settings().end == EndMode::Loop);
    CHECK(row->marked(Part::Loop));
    CHECK(stack.currentIndex() == index + 1);
    stack.undo();
    CHECK(c.clip().settings() == s);
  });
}

TEST_CASE("The states of a new clip are selected where its lane has a port", "[launcher][gui][fullview][selection]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    REQUIRE(f.launcher.clips.size() == 1);
    const auto filled = f.launcher.clips.begin()->id();
    f.doubleClick(f.cell(0, 1));
    score::test::spin(50);
    REQUIRE(f.launcher.clips.size() == 2);
    auto& c = *ossia::find_if(
        f.launcher.clips, [&](const auto& clip) { return clip.id() != filled; });
    auto& content = c.content();
    // Only what its lane gives it
    REQUIRE_FALSE(content.processes.empty());
    REQUIRE(ossia::all_of(
        content.processes, [](const auto& p) { return p.madeByParent(); }));

    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(f.doc);
    auto& around = pres.displayedInterval();
    auto& gv = pres.view().view();
    const auto click = [&](const Scenario::StateModel& state) {
      for(auto item : pres.view().scene().items())
        if(auto v = dynamic_cast<Scenario::StateView*>(item);
           v && &v->presenter().model() == &state)
        {
          const QPointF at = gv.mapFromScene(v->mapToScene(QPointF{}));
          for(const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
          {
            QMouseEvent ev{
                type,
                at,
                gv.viewport()->mapToGlobal(at),
                Qt::LeftButton,
                type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                {}};
            QApplication::sendEvent(gv.viewport(), &ev);
          }
          score::test::spin(30);
          return true;
        }
      return false;
    };
    for(int entry = 0; entry < 2; entry++)
    {
      CAPTURE(entry);
      pres.setDisplayedInterval(&content);
      score::test::spin(200);
      CHECK_FALSE(pres.isNodal());
      for(auto* state : {&c.clip().startState(), &c.clip().endState()})
      {
        CHECK(click(*state));
        CHECK(state->selection.get());
      }
      pres.setDisplayedInterval(&around);
      score::test::spin(100);
    }

    // One with an effect is still shown as nodes
    pres.setDisplayedInterval(&f.launcher.clips.at(filled).content());
    score::test::spin(100);
    CHECK(pres.isNodal());
    pres.setDisplayedInterval(&around);
    score::test::spin(100);
  });
}

TEST_CASE("What is dropped on the inputs or the outputs of a clip goes between them", "[launcher][gui][drop][nodal]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    REQUIRE(f.launcher.clips.size() == 1);
    auto& content = f.launcher.clips.begin()->content();
    const auto port = [&](bool in) -> Process::ProcessModel& {
      for(auto& p : content.processes)
        if(p.madeByParent() && p.inlets().empty() == in)
          return p;
      FAIL("no box for the ports");
      std::abort();
    };
    QMimeData mime;
    processMime(f, "Gain", mime);
    for(const bool in : {true, false})
    {
      CAPTURE(in);
      std::vector<const Process::ProcessModel*> before;
      for(auto& p : content.processes)
        before.push_back(&p);
      REQUIRE(f.ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
          f.ctx, content, port(in).position() + QPointF{10., 5.}, mime));
      score::test::spin(50);
      REQUIRE(content.processes.size() == before.size() + 1);

      std::vector<QRectF> nodes;
      for(auto& p : content.processes)
      {
        nodes.push_back(Scenario::nodeRect(p, f.ctx).translated(p.position()));
        if(ossia::contains(before, &p))
          continue;
        CHECK(port(true).position().x() < p.position().x());
        CHECK(p.position().x() < port(false).position().x());
      }
      for(std::size_t i = 0; i < nodes.size(); i++)
        for(std::size_t j = 0; j < i; j++)
          CHECK_FALSE(nodes[i].intersects(nodes[j]));
      f.doc.commandStack().undo();
      score::test::spin(20);
      CHECK(content.processes.size() == before.size());
    }
  });
}

TEST_CASE("What starts and ends a clip is at its sides", "[launcher][gui][paint][trigger]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(0, 0, "loop", true);
    f.clip(0, 1, "plain", true);
    f.clip(0, 2, "sends", true);
    using enum Scenario::TriggerLook;
    const CellIndex at{0, 0};
    const auto cell = f.view.rect(at);
    const auto picture = [&] { return drawn(f, cell); };
    const auto button = [&] { return f.view.rect(Spot::LaunchClip, at); };
    f.click(f.cell(0, 0));
    f.mouse(QEvent::MouseMove, f.center(Spot::StopAll));
    const auto plain = picture();
    const auto before = button();
    const auto e = State::parseExpression(QStringLiteral("{ %a:/b% > 0.5 }")).value();

    // Its line has room for the icon of what it plays
    CHECK(f.view.trigger(at) == None);
    f.step("a trigger", [&] {
      EditBuilder b{f.ctx};
      auto p = clip.placement();
      p.launch.trigger.expression = e;
      b.place(clip, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SetClipsLaunch{b.finish()});
    }, [&] {
      CHECK(f.view.trigger(at) == Broken);
      CHECK(button().left() == before.left() + 15.);
      CHECK(f.view.triggerRect(at).right() == cell.left() + 15.);
      CHECK(picture() != plain);
      f.asked.clear();
      f.click(button().center());
      CHECK(f.asked.size() == 2);
      f.mouse(QEvent::MouseMove, f.center(Spot::StopAll));
      f.shot("side-trigger");
    });
    CHECK(button() == before);
    CHECK(picture() == plain);

    // Those of its content, as in a scenario
    auto& content = clip.clip();
    f.step("a condition", [&] {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::SetCondition{content.startEvent(), State::Expression{e}});
    }, [&] {
      CHECK(f.view.trigger(at) == None);
      CHECK(button().left() == before.left() + 15.);
      CHECK(picture() != plain);
    });
    const auto last = f.view.rect({0, 2});
    const auto quiet = drawn(f, last);
    auto& sends = *f.launcher.at(f.launcher.lanes()[0].id, f.launcher.rows()[2].scene);
    const auto send = [&](const Scenario::StateModel& state) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::AddMessagesToState{
              state, {State::Message{*State::parseAddressAccessor("a:/b"), 1.f}}});
    };
    f.step("messages at the start", [&] { send(sends.clip().startState()); }, [&] {
      const auto ring = drawn(f, last);
      CHECK(ring != quiet);
      // On its line: nothing moves
      CHECK(ring.copy(0, 16, ring.width(), ring.height() - 16)
            == quiet.copy(0, 16, quiet.width(), quiet.height() - 16));
    });
    send(sends.clip().startState());
    send(sends.clip().endState());
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::SetCondition{content.startEvent(), State::Expression{e}});
    {
      EditBuilder b{f.ctx};
      auto p = clip.placement();
      p.launch.trigger.expression = e;
      p.launch.release.expression = e;
      b.place(clip, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SetClipsLaunch{b.finish()});
    }
    f.shot("sides");
    f.view.setHeight(100.);
    f.shot("sides-low");
    CHECK(f.view.rect(Spot::LaunchClip, at).left() == f.view.rect(at).left() + 4.);
  });
}

TEST_CASE("A lane ignores the scenes by its sign", "[launcher][gui][undo]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    const auto header = f.view.rect({0, -1});
    const auto sign = f.center(Spot::IgnoreScenes, {0, -1});
    REQUIRE(header.contains(sign));
    REQUIRE(f.view.hit(sign).spot == Spot::IgnoreScenes);
    const auto off = drawn(f, header);
    f.step("on", [&] { f.click(sign); }, [&] {
      CHECK(f.launcher.lanes()[0].ignoresScenes);
      f.mouse(QEvent::MouseMove, f.cell(0, 0));
      CHECK(drawn(f, header) != off);
      f.shot("ignores");
    });
    CHECK_FALSE(f.launcher.lanes()[0].ignoresScenes);
    f.mouse(QEvent::MouseMove, f.cell(0, 0));
    CHECK(drawn(f, header) == off);
    // It is only shown there
    f.mouse(QEvent::MouseMove, header.topLeft() + QPointF{40., 8.});
    CHECK(drawn(f, f.view.rect(Spot::IgnoreScenes, {0, -1}))
          != drawn(f, f.view.rect(Spot::IgnoreScenes, {0, -1}).translated(-40., 0.)));
  });
}

TEST_CASE("The quantization has its sign", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    auto& itv = score::test::base_interval(f.doc);
    const auto r = f.view.rect(Spot::Quantization);
    const QRectF sign{r.x() + 6., r.y(), 16., r.height()};
    std::vector<QImage> looks;
    for(const double rate : {0., 4., 1.})
    {
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Scenario::Command::SetSceneSettings{
          itv, rate, std::chrono::milliseconds{0}});
      const auto img = drawn(f, sign);
      for(const auto& other : looks)
        CHECK(img != other);
      looks.push_back(img);
      f.shot(QStringLiteral("quantization-%1").arg(rate));
    }
    QMenu menu;
    Scenario::fillSceneQuantizationMenu(menu, f.launcher, f.ctx);
    int icons = 0;
    for(auto act : menu.actions())
      icons += !act->icon().isNull();
    CHECK(icons == menu.actions().size() - 1);
  });
}

TEST_CASE("The next scene and the next lane have their places", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.shot("nothing");
    const auto scene = f.view.rect(Spot::AddScene), lane = f.view.rect({0, -1});
    CHECK(scene.width() == f.view.rect({0, 0}).width());
    CHECK(scene.left() == f.view.rect({0, 0}).left());
    CHECK(f.view.hit(scene.center()).spot == Spot::AddScene);
    CHECK(f.view.hit(lane.center()).spot == Spot::AddLane);
    // Nothing is drawn after them
    const auto background = QColor{Qt::black}.rgb();
    const auto after = drawn(f, {scene.right() + 1., 0., 200., 200.});
    const auto below = drawn(f, {0., lane.bottom() + 1., 400., 60.});
    for(const auto& img : {after, below})
      for(int y = 0; y < img.height(); y += 3)
        for(int x = 0; x < img.width(); x += 3)
          if(img.pixel(x, y) != background)
            FAIL(x << " " << y);
    f.click(scene.center());
    f.type("One");
    REQUIRE(f.launcher.rows().size() == 1);
    f.shot("one-scene");
    f.click(f.center(Spot::AddLane, {0, -1}));
    f.type("Bass");
    REQUIRE(f.launcher.lanes().size() == 1);
    CHECK(f.view.rect(Spot::AddScene).width() == f.view.rect({0, 0}).width());
    f.shot("one-of-each");
  });
}

TEST_CASE("The picture of a clip is whole, at the right of its cell", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    const auto file = f.dir.filePath("high.png");
    QImage high{40, 120, QImage::Format_RGB32};
    high.fill(Qt::red);
    REQUIRE(high.save(file));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    const QPoint at = f.gv.mapFromScene(f.view.mapToScene(f.cell(0, 0)));
    QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &enter);
    QApplication::sendEvent(f.gv.viewport(), &move);
    QApplication::sendEvent(f.gv.viewport(), &ev);
    score::test::spin(50);
    if(f.launcher.clips.empty())
      SKIP("no process for images");
    const auto cell = f.view.rect({0, 0});
    CHECK(cell.height() == 72.);
    const auto img = drawn(f, cell);
    int left = img.width(), right = 0, top = img.height(), bottom = 0;
    for(int y = 0; y < img.height(); y++)
      for(int x = 0; x < img.width(); x++)
        if(const QColor c = img.pixelColor(x, y); c.red() > 240 && c.green() < 10 && c.blue() < 10)
        {
          left = std::min(left, x);
          right = std::max(right, x);
          top = std::min(top, y);
          bottom = std::max(bottom, y);
        }
    // The last pixel before the margin
    CHECK(right == img.width() - 1 - 1 - 6);
    const double width = right - left + 1, height = bottom - top + 1;
    CHECK(height > 40.);
    CHECK(height / width == Catch::Approx(3.).epsilon(0.1));
    f.shot("picture");
  });
}

TEST_CASE("Files dropped on the header of a lane replace nothing", "[launcher][gui][drop][undo]")
{
  const bool inNodal = GENERATE(false, true);
  CAPTURE(inNodal);
  score::test::run_in_gui_app([inNodal](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc, inNodal};
    auto& kept = f.clip(0, 0, "kept");
    auto& later = f.clip(0, 2, "later");
    f.clip(1, 1, "other");
    REQUIRE(f.launcher.rows().size() == 3);
    const auto lane = f.launcher.lanes()[0].id;
    const auto header = f.view.rect({0, -1}).topLeft() + QPointF{30., 8.};
    const auto file = [&](const char* name) {
      const auto path = f.dir.filePath(QString::fromLatin1(name) + ".wav");
      write_beats(path);
      return QUrl::fromLocalFile(path);
    };
    const QList<QUrl> urls{file("one"), file("two"), file("three")};
    const auto drop = [&](const QList<QUrl>& files) {
      QMimeData mime;
      mime.setUrls(files);
      const QPoint at = f.gv.mapFromScene(f.view.mapToScene(header));
      QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &enter);
      QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &move);
      CHECK(f.view.ghosts() == std::vector<CellIndex>{{0, -1}});
      QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &ev);
      score::test::spin(30);
    };
    const auto names = [&] {
      QStringList res;
      for(const auto& row : f.launcher.rows())
        if(const auto c = f.launcher.at(lane, row.scene))
          res.push_back(c->metadata().getName());
        else
          res.push_back("-");
      return res;
    };
    auto& stack = f.doc.commandStack();
    const auto once = [&](const QList<QUrl>& files, const QStringList& expected) {
      const auto index = stack.currentIndex();
      drop(files);
      CHECK(stack.currentIndex() == index + 1);
      CHECK(names() == expected);
      CHECK(f.launcher.at(lane, f.launcher.rows()[0].scene) == &kept);
      CHECK(f.launcher.at(lane, f.launcher.rows()[2].scene) == &later);
      stack.undo();
      CHECK(names() == QStringList{"kept", "-", "later"});
      CHECK(f.launcher.rows().size() == 3);
    };
    once({urls[0]}, {"kept", "one", "later"});
    once(urls, {"kept", "one", "later", "two", "three"});
  });
}

TEST_CASE("A file that makes an effect goes after the lane it is dropped on", "[launcher][gui][drop][undo]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    REQUIRE(f.launcher.clips.size() == 1);
    const auto outlet = f.launcher.lanePorts().find(
        f.launcher.lanes()[0].id, Process::PortType::Audio);
    REQUIRE(outlet);
    auto& itv = score::test::base_interval(f.doc);

    // Its files make an effect
    struct Handler final : Process::ProcessDropHandler
    {
      UuidKey<Process::ProcessModel> made;
      ConcreteKey concreteKey() const noexcept override { return ConcreteKey{made.impl()}; }
      QSet<QString> fileExtensions() const noexcept override { return {"zzeffect"}; }
      UuidKey<Process::ProcessModel> processKey() const noexcept override { return made; }
      void dropPath(
          std::vector<ProcessDrop>& drops, const score::FilePath& path,
          const score::DocumentContext&) const noexcept override
      {
        ProcessDrop d;
        d.creation.key = made;
        d.creation.prettyName = path.basename;
        drops.push_back(std::move(d));
      }
    };
    auto handler = std::make_unique<Handler>();
    for(const auto& factory : f.ctx.app.interfaces<Process::ProcessFactoryList>())
      if(factory.prettyName() == "Gain")
        handler->made = factory.concreteKey();
    const_cast<Process::ProcessDropHandlerList&>(
        f.ctx.app.interfaces<Process::ProcessDropHandlerList>())
        .insert(std::move(handler));
    QList<QUrl> urls;
    for(const char* name : {"first.zzeffect", "second.zzeffect"})
    {
      QFile file{f.dir.filePath(name)};
      REQUIRE(file.open(QIODevice::WriteOnly));
      file.write("x");
      urls.push_back(QUrl::fromLocalFile(file.fileName()));
    }
    QMimeData mime;
    mime.setUrls(urls);
    auto& stack = f.doc.commandStack();
    // One that is off, and has its place among the others
    {
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(f.doc);
      const auto id = getStrongId(model.cables);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Dataflow::CreateCable{
          model, id, Process::CableType::ImmediateGlutton, *outlet, *itv.inlet});
      model.cables.at(id).setEnabled(false);
      model.cables.at(id).setOrder(3);
    }
    const auto count = itv.processes.size();
    const auto index = stack.currentIndex();
    const QPoint at = f.gv.mapFromScene(
        f.view.mapToScene(f.view.rect({0, -1}).topLeft() + QPointF{30., 8.}));
    QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &enter);
    QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &move);
    QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &ev);
    score::test::spin(30);

    CHECK(stack.currentIndex() == index + 1);
    CHECK(f.launcher.clips.size() == 1);
    CHECK(itv.processes.size() == count + 2);
    const auto next = [&](const Process::Outlet& from) {
      REQUIRE(from.cables().size() == 1);
      auto& in = from.cables().front().find(f.ctx).sink().find(f.ctx);
      return safe_cast<const Process::ProcessModel*>(in.parent());
    };
    const auto first = next(*outlet);
    CHECK(first->metadata().getName() == "first");
    const auto second
        = next(*Scenario::firstOutletOfType(*first, Process::PortType::Audio));
    CHECK(second->metadata().getName() == "second");
    const auto check_cable = [&](const Process::Outlet& from) {
      REQUIRE(from.cables().size() == 1);
      const auto& cable = from.cables().front().find(f.ctx);
      CHECK(&cable.sink().find(f.ctx) == itv.inlet.get());
      CHECK(!cable.enabled());
      CHECK(cable.order() == 3);
    };
    check_cable(*Scenario::firstOutletOfType(*second, Process::PortType::Audio));
    stack.undo();
    CHECK(itv.processes.size() == count);
    check_cable(*outlet);
  });
}

TEST_CASE("A clip that plays has a button to stop it", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    // Tall, with two lines, with one
    const double height = GENERATE(Fixture::height, 110., 80.);
    CAPTURE(height);
    f.view.setHeight(height);
    auto& a = f.clip(0, 0, "a");
    auto& b = f.clip(1, 0, "b");
    const CellIndex at{0, 0};
    CHECK(a.launch().mode == LaunchMode::Retrigger);
    const auto whole = f.view.rect(Spot::LaunchClip, at);
    CHECK(f.view.rect(Spot::StopClip, at).isEmpty());
    const auto lane = f.launcher.lanes()[0].id;
    //! Where the sign that launches is, in its button
    const auto sign = [&] {
      const auto img = drawn(f, whole);
      const auto back = img.pixelColor(3, 3);
      QRect res;
      for(int y = 1; y < img.height() - (img.height() > 20 ? 10 : 5); y++)
        for(int x = 4; x < img.width() - 1; x++)
        {
          const auto c = img.pixelColor(x, y);
          if(std::abs(c.red() - back.red()) + std::abs(c.green() - back.green())
                 + std::abs(c.blue() - back.blue())
             > 60)
            res |= QRect{x, y, 1, 1};
        }
      return res;
    };
    const auto stopped = sign();
    CHECK_FALSE(stopped.isEmpty());

    f.launcher.setStatus({{lane, {.playing = a.id()}}});
    const auto play = f.view.rect(Spot::LaunchClip, at),
               stop = f.view.rect(Spot::StopClip, at);
    REQUIRE_FALSE(stop.isEmpty());
    // What launches it stays in its place, what stops it is at its right
    CHECK(play == whole);
    CHECK(stop.left() == play.right());
    CHECK(stop.top() == play.top());
    CHECK(stop.bottom() == play.bottom());
    CHECK(f.view.rect(Spot::StopClip, {1, 0}).isEmpty());
    const auto plays = sign();
    CHECK(std::abs(plays.center().x() - stopped.center().x()) <= 1);
    CHECK(std::abs(plays.center().y() - stopped.center().y()) <= 1);
    f.shot(QStringLiteral("both-buttons-%1").arg(int(height)));

    f.click(play.center());
    REQUIRE(f.asked.size() == 2);
    CHECK(f.asked[0].kind == Request::Press);
    f.asked.clear();
    f.click(stop.center());
    REQUIRE(f.asked.size() == 1);
    CHECK(f.asked[0].kind == Request::StopLane);
    CHECK(f.asked[0].lane == lane);
    CHECK(a.selection.get());
    CHECK_FALSE(b.selection.get());
    score::test::check_exposed_parts(f.view);

    // Without room for both, it launches.
    f.view.setHeight(24.);
    f.view.setFitted(true);
    f.view.setWidth(100.);
    CHECK(f.view.rect(Spot::StopClip, at).isEmpty());
  });
}

TEST_CASE("The scroll bars of the grid are dragged and clicked", "[launcher][gui][scroll]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    CHECK(f.view.rect(Spot::ScrollLanes).isEmpty());
    CHECK(f.view.rect(Spot::ScrollScenes).isEmpty());
    f.clip(19, 29, "b");
    f.view.scrollBy({-10000., -10000.});
    const auto lanes = f.view.rect(Spot::ScrollLanes),
               scenes = f.view.rect(Spot::ScrollScenes);
    REQUIRE_FALSE(lanes.isEmpty());
    REQUIRE_FALSE(scenes.isEmpty());
    CHECK(scenes.bottom() <= Fixture::height);
    CHECK_FALSE(scenes.intersects(f.view.rect(CellIndex{-1, 0})));
    f.shot("scroll-bars");
    const auto index = f.doc.commandStack().currentIndex();
    const auto first = f.view.rect({0, 0});

    f.drag(scenes.topLeft() + QPointF{4., 4.}, scenes.topRight() + QPointF{50., 4.});
    CHECK(f.view.rect(Spot::AddScene).right() <= Fixture::width);
    CHECK(f.view.rect({0, 0}).x() < first.x() - 1000.);
    f.drag(scenes.topRight() + QPointF{-4., 4.}, scenes.topLeft() - QPointF{50., -4.});
    CHECK(f.view.rect({0, 0}) == first);

    f.drag(lanes.topLeft() + QPointF{4., 4.}, lanes.bottomLeft() + QPointF{4., 80.});
    CHECK(f.view.rect({20, -1}).bottom() <= scenes.top());
    CHECK(f.view.rect({0, 0}).y() < first.y() - 100.);
    f.drag(lanes.bottomLeft() + QPointF{4., -4.}, lanes.topLeft() + QPointF{4., -80.});
    CHECK(f.view.rect({0, 0}) == first);

    // Where there is no handle, it comes there
    f.click({scenes.center().x(), scenes.center().y()});
    const auto half = f.view.rect({0, 0}).x();
    CHECK(half < first.x() - 500.);
    f.drag(
        {scenes.center().x(), scenes.center().y()},
        {scenes.center().x() + 30., scenes.center().y()});
    CHECK(f.view.rect({0, 0}).x() < half);

    CHECK(f.asked.empty());
    CHECK(f.doc.commandStack().currentIndex() == index);
    score::test::check_exposed_parts(f.view);
  });
}

TEST_CASE("The places that do not exist yet are weaker while something is dragged", "[launcher][gui][drop][paint]")
{
  inFixture([](Fixture& f) {
    const auto path = f.dir.filePath("one.wav");
    score::test::write_ramp_wav(path, 48000, 24000);
    QMimeData file;
    file.setUrls({QUrl::fromLocalFile(path)});
    // Future places have no cell fill. Give the scene the score's canvas.
    const auto canvas = Process::GridStyle::instance().background;
    f.scene.setBackgroundBrush(QBrush{canvas});
    const auto strongest = [&](CellIndex i, bool wholeStrip = false) {
      const auto img = drawn(f, f.view.rect(i));
      const QColor back = img.pixelColor(14, 8);
      std::pair res{1., 1.};
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < 12; x++)
        {
          // Exclude the gutter and the stop square when measuring corner ink.
          const int edge = std::min(y, img.height() - 1 - y);
          if(!wholeStrip && (x == 0 || edge == 0 || edge >= 12))
            continue;
          const auto ink = img.pixelColor(x, y);
          res = std::max(
              res, std::pair{score::contrast(ink, back), score::contrast(ink, canvas)});
        }
      return res;
    };
    // With no scenes or lanes, only the first place is marked.
    f.mouse(QEvent::MouseMove, f.center(Spot::AddLane));
    CHECK(strongest({0, 0}).first > 1.15);
    CHECK(strongest({0, 1}, true).first < 1.05);
    f.clip(0, 0, "a");
    f.clip(1, 1, "b");
    // At rest too they are there, close to what is behind them
    f.mouse(QEvent::MouseMove, f.center(Spot::Lane, {1, -1}));
    f.shot("places-at-rest");
    const auto contrastCell = strongest({1, 0}).first;
    for(const auto& i : {CellIndex{1, 2}, CellIndex{0, 2}, CellIndex{2, 0}})
    {
      const auto contrast = strongest(i).first;
      CAPTURE(i.lane, i.row, contrastCell, contrast);
      CHECK(contrast > 1.15);
      CHECK(contrast < 2.5);
      CHECK(contrast < 0.75 * contrastCell);
    }
    // Not after what adds a scene, dragged or not
    const auto beyond = [&] {
      for(int lane : {0, 1, 2})
      {
        CAPTURE(lane);
        REQUIRE(!f.view.rect({lane, 3}).isEmpty());
        CHECK(strongest({lane, 3}, true).first < 1.05);
      }
    };
    REQUIRE(f.launcher.rows().size() == 2);
    beyond();
    CHECK(strongest({2, 2}).first > 1.15);
    CHECK(strongest({3, 0}, true).first < 1.05);
    // The place directly under the pointer remains a target.
    f.mouse(QEvent::MouseMove, f.cell(1, 3));
    CHECK(strongest({1, 3}).first > 2.5);
    CHECK(strongest({0, 3}, true).first < 1.05);
    f.mouse(QEvent::MouseMove, f.center(Spot::Lane, {1, -1}));

    const QPoint at = f.gv.mapFromScene(f.view.mapToScene(f.cell(0, 0)));
    QDragEnterEvent enter{at, Qt::CopyAction, &file, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &enter);
    QDragMoveEvent move{at, Qt::CopyAction, &file, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &move);
    REQUIRE(enter.isAccepted());
    REQUIRE(move.isAccepted());
    REQUIRE(f.view.ghosts() == std::vector<CellIndex>{{0, 0}});
    f.shot("places");
    const auto [contrastThere, there] = strongest({1, 0});
    const auto [contrastLater, later] = strongest({1, 2});
    CAPTURE(contrastThere, there, contrastLater, later);
    CHECK(contrastThere >= 4.5);
    CHECK(contrastLater >= 4.5);
    CHECK(contrastLater < contrastThere);
    // Compare the inks on the same ground, independent of contrast polarity.
    CHECK(later < 0.8 * there);
    beyond();
    CHECK(strongest({3, 0}, true).first < 1.05);
    const auto to = f.gv.mapFromScene(f.view.mapToScene(f.cell(0, 3)));
    QDragMoveEvent over{to, Qt::CopyAction, &file, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &over);
    REQUIRE(over.isAccepted());
    CHECK(f.view.ghosts() == std::vector<CellIndex>{{0, 2}});
    beyond();
    QDragLeaveEvent leave;
    QApplication::sendEvent(f.gv.viewport(), &leave);
    CHECK(f.view.ghosts().empty());
    CHECK(strongest({1, 0}).first == contrastCell);
    CHECK(strongest({1, 2}).first < 0.75 * contrastCell);

    f.view.setWidth(520.);
    REQUIRE(f.view.boundingRect().contains(f.view.rect({2, 3})));
    beyond();
    f.clip(19, 0, "c");
    f.view.scrollBy({0., 1e6});
    REQUIRE(f.view.rect({0, 0}).y() < 0.);
    REQUIRE(f.view.boundingRect().contains(f.view.rect({20, 3})));
    CHECK(strongest({20, 2}).first > 1.15);
    CHECK(strongest({20, 3}, true).first < 1.05);
  });
}

TEST_CASE("One line around the header of a scene, under it", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 1, "b");
    EditBuilder edit{f.ctx};
    edit.create(
        f.launcher, f.launcher.lanes().front().id,
        Id<Process::Scene>{Launcher::Model::firstUnknownScene}, TimeVal::fromMsecs(500.));
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{edit.finish()});
    const auto rows = f.launcher.rows();
    REQUIRE(rows.size() == 3);
    REQUIRE(rows[0].known);
    REQUIRE(rows[1].known);
    REQUIRE_FALSE(rows[2].known);
    const auto check = [&](int row) {
      CAPTURE(row, rows[row].known);
      const auto img
          = drawn(f, f.view.rect(CellIndex{-1, row}).adjusted(1., 0., -1., -1.));
      const int w = img.width(), h = img.height();
      REQUIRE(w > 3);
      REQUIRE(h > 5);
      const auto ground = img.pixelColor(w - 2, 3);
      CHECK(img.pixelColor(0, h / 2) == ground);
      CHECK(img.pixelColor(1, h / 2) == ground);
      const auto line = img.pixelColor(w / 2, h - 1);
      CHECK(line != ground);
      CHECK(line.rgb() == rows[row].color.getBrush().color().rgb());
      bool solid = true;
      for(int x = 0; x < w; x++)
        solid &= img.pixelColor(x, h - 1) == line && img.pixelColor(x, h - 2) == line;
      CHECK(solid);
      for(int x : {0, w / 2, w - 1})
      {
        CHECK(img.pixelColor(x, h - 1) == line);
        CHECK(img.pixelColor(x, h - 2) == line);
        CHECK(img.pixelColor(x, h - 3) == ground);
      }
    };
    auto& skin = score::Skin::instance();
    const auto before = skin.toJson();
    const auto restore = qScopeGuard([&] { skin.load(before, score::Skin::Colours); });
    for(const auto& [path, light] :
        {std::pair{":/skin/SolarizedLightSkin.json", true},
         std::pair{":/skin/DefaultSkin.json", false}})
    {
      CAPTURE(path);
      QFile file{QString::fromUtf8(path)};
      REQUIRE(file.open(QIODevice::ReadOnly));
      skin.load(QJsonDocument::fromJson(file.readAll()).object(), score::Skin::Colours);
      CHECK(skin.isLight() == light);
      for(double height : {120., Fixture::height})
      {
        CAPTURE(height);
        f.view.setHeight(height);
        for(int row : {0, 1, 2})
        {
          f.mouse(QEvent::MouseMove, f.center(Spot::Lane, {1, -1}));
          check(row);
          f.mouse(QEvent::MouseMove, f.center(Spot::LaunchScene, {-1, row}));
          check(row);
        }
      }
    }
    f.shot("scene-headers");
  });
}

TEST_CASE("What is behind the grid is seen", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.root.setBrush(QColor{255, 0, 255});
    const auto img = drawn(f, f.view.boundingRect());
    const auto seen = [&](QPointF p) {
      return img.pixelColor(p.toPoint()) == QColor{255, 0, 255};
    };
    const auto next = f.view.rect(Spot::AddScene);
    CHECK(seen({Fixture::width - 3., Fixture::height - 3.}));
    CHECK_FALSE(seen(f.view.rect(CellIndex{0, 0}).center()));
    CHECK_FALSE(seen(f.view.rect(CellIndex{0, -1}).topLeft() + QPointF{40., 25.}));
    CHECK(next.isValid());
    f.shot("behind");
  });
}

TEST_CASE("Tab with a lane selected adds a process after it", "[launcher][gui][ports][undo]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    const auto outlet = f.launcher.lanePorts().find(
        f.launcher.lanes()[0].id, Process::PortType::Audio);
    REQUIRE(outlet);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(f.doc);
    auto& gv = pres.view().view();
    pres.setDisplayedProcess(&f.launcher);
    score::test::spin(100);
    Launcher::View* grid{};
    for(auto item : gv.scene()->items())
      if(auto v = dynamic_cast<Launcher::View*>(item); v && v->isVisible())
        grid = v;
    REQUIRE(grid);
    const auto header
        = gv.mapFromScene(grid->mapToScene(grid->rect({0, -1}).topLeft() + QPointF{40., 10.}));
    for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
    {
      QMouseEvent ev{
          type, QPointF{header}, gv.viewport()->mapToGlobal(QPointF{header}), Qt::LeftButton,
          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {}};
      QApplication::sendEvent(gv.viewport(), &ev);
    }
    auto& itv = score::test::base_interval(f.doc);
    const auto count = itv.processes.size();
    auto& stack = f.doc.commandStack();
    const auto index = stack.currentIndex();
    QKeyEvent press{QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier};
    QApplication::sendEvent(&gv, &press);
    score::test::spin(50);
    auto picker = dynamic_cast<Library::ProcessPicker*>(QApplication::activePopupWidget());
    REQUIRE(picker);
    picker->setSearch("Gain");
    REQUIRE(picker->accept());
    score::test::spin(50);
    CHECK(stack.currentIndex() == index + 1);
    CHECK(f.launcher.clips.size() == 1);
    REQUIRE(itv.processes.size() == count + 1);
    REQUIRE(outlet->cables().size() == 1);
    const auto sink
        = outlet->cables().front().find(f.ctx).sink().find(f.ctx).parent();
    CHECK(sink->parent() == &itv);
    stack.undo();
    CHECK(itv.processes.size() == count);
    CHECK(outlet->cables().empty());
    pres.setDisplayedInterval(&itv);
  });
}

TEST_CASE("What a process hears first chooses the outlet of the lane", "[launcher][gui][ports][drop]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    const auto lane = f.launcher.lanes()[0].id;
    for(auto type : {Process::PortType::Texture, Process::PortType::Midi})
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          f.launcher.lanePorts().makeAdd(lane, false, type, {}));
    REQUIRE(f.launcher.lanePorts().forwardedBy(lane).size() == 3);
    const auto& all = f.ctx.app.interfaces<Process::ProcessFactoryList>();
    const auto js = ossia::find_if(
        all, [](const auto& p) { return p.prettyName() == "Javascript"; });
    if(js == all.end())
      SKIP("no scripts");
    const auto midiFirst = GENERATE(true, false);
    const QString midi = "MidiInlet { objectName: \"Notes\" } ",
                  audio = "AudioInlet { objectName: \"Sound\" } ";
    QMimeData mime;
    Mime<Process::ProcessData>::Serializer{mime}.serialize(
        {js->concreteKey(), "both",
         "import Score 1.0\nScript { " + (midiFirst ? midi + audio : audio + midi)
             + "AudioOutlet { } }"});
    const QPoint at = f.gv.mapFromScene(
        f.view.mapToScene(f.view.rect({0, -1}).topLeft() + QPointF{30., 8.}));
    QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &enter);
    QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &move);
    QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &ev);
    score::test::spin(50);
    const auto cabled = [&](Process::PortType t) {
      return f.launcher.lanePorts().find(lane, t)->cables().size();
    };
    CHECK(cabled(Process::PortType::Midi) == (midiFirst ? 1 : 0));
    CHECK(cabled(Process::PortType::Audio) == (midiFirst ? 0 : 1));
  });
}

TEST_CASE("A name is typed where it is written", "[launcher][gui][keys][paint]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "Name");
    {
      EditBuilder e{f.ctx};
      changeLane(
          e, f.launcher, f.launcher.lanes()[0].id, [](Lane& l) { l.name = "Name"; });
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
    }
    const auto src = Scenario::closestParentWithScenes(f.launcher);
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::RenameScene{*src.interval, a.scene(), "Name"});
    const auto at = GENERATE(CellIndex{0, 0}, CellIndex{0, -1}, CellIndex{-1, 0});
    CAPTURE(at.lane, at.row);
    f.click(
        at.lane < 0   ? f.center(Spot::Scene, at)
        : at.row < 0 ? f.view.rect(at).topLeft() + QPointF{40., 10.}
                      : f.cell(0, 0));
    f.mouse(QEvent::MouseMove, {Fixture::width - 3., Fixture::height - 3.});
    const auto where = f.view.nameRect(at);
    const auto before = drawn(f, f.view.rect(at));
    f.key(Qt::Key_F2);
    const auto editor = f.view.editor();
    REQUIRE(editor);
    CHECK(editor->place() == where);
    auto line = &editor->line();
    line->deselect();
    line->setReadOnly(true);
    f.shot(QStringLiteral("typed-%1-%2").arg(at.lane).arg(at.row));
    const auto after = drawn(f, f.view.rect(at));
    // The letters are the same, in the same place, on the same ground
    const QPoint offset = (where.topLeft() - f.view.rect(at).topLeft()).toPoint();
    const int width = QFontMetrics{score::Skin::instance().Medium8Pt}.horizontalAdvance("Name");
    int different = 0;
    for(int y = 0; y < before.height(); y++)
      for(int x = 0; x < before.width(); x++)
      {
        // The caret
        if(x >= offset.x() + width - 1 && x <= offset.x() + width + 2)
          continue;
        // What is after the name in its line is hidden
        if(x > offset.x() + width + 2 && y >= offset.y()
           && y < offset.y() + where.height())
          continue;
        const QColor p = before.pixelColor(x, y), q = after.pixelColor(x, y);
        different += std::abs(p.red() - q.red()) > 24 || std::abs(p.green() - q.green()) > 24
                     || std::abs(p.blue() - q.blue()) > 24;
      }
    CHECK(different == 0);
    line->setReadOnly(false);
    line->selectAll();
    f.type("Other");
  });
}

TEST_CASE("Scenes are copied, cut and pasted whole", "[launcher][gui][keys][scenes][undo]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    f.clip(1, 1, "b");
    // Another launcher of the same interval
    auto& other = Fixture::add<Launcher::Model>(f.doc);
    const auto scene = [&](int row) { return f.launcher.rows()[row].scene; };
    REQUIRE(other.rows().size() == f.launcher.rows().size());
    if(other.lanes().empty())
    {
      EditBuilder e{f.ctx};
      addLane(e, other);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
    }
    {
      EditBuilder e{f.ctx};
      e.create(
          other, other.lanes()[0].id, scene(0), TimeVal::fromMsecs(500.),
          [](LauncherClip& c) { c.metadata().setName("elsewhere"); });
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{e.finish()});
    }
    const auto& itv = *f.launcher.scenesInterval();
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::RenameScene{itv, scene(0), "Verse"});
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::SetSceneLaunch{itv, scene(0), 2., std::nullopt});
    const auto header = [&](int row) { return f.cell(-1, row) - QPointF{20., 0.}; };
    const auto names = [&] {
      QStringList res;
      for(const auto& s : itv.scenes()->scenes)
        res.push_back(s.name);
      return res;
    };
    const auto start = names();
    const auto held = [&](const Launcher::Model& l, const Id<Process::Scene>& s) {
      QStringList res;
      for(const auto& c : l.clips)
        if(c.scene() == s)
          res.push_back(c.metadata().getName());
      return res;
    };

    f.click(header(0));
    REQUIRE(f.grid.presenter->copy());
    f.click(header(1));
    f.step("copied", [&] { REQUIRE(f.grid.presenter->paste()); }, [&] {
      REQUIRE(names().size() == start.size() + 1);
      CHECK(names()[0] == "Verse");
      CHECK(names()[1] == start[1]);
      CHECK(names()[2] != "Verse");
      CHECK(names()[2].startsWith("Verse"));
      CHECK(itv.scenes()->scenes[2].quantization == 2.);
      CHECK(held(f.launcher, scene(2)) == QStringList{"a"});
      CHECK(held(other, scene(2)) == QStringList{"elsewhere"});
      CHECK(f.view.cursorCell() == CellIndex{-1, 2});
    });

    f.click(header(0));
    const auto was = scene(0);
    f.step("cut", [&] { REQUIRE(f.grid.presenter->cut()); }, [&] {
      CHECK(names() == start.mid(1));
      CHECK(f.launcher.rows().size() == start.size() - 1);
      CHECK(f.launcher.clips.size() == 1);
      CHECK(other.clips.empty());

      f.click(header(0));
      REQUIRE(f.grid.presenter->paste());
      CHECK(names().size() == start.size());
      CHECK(names()[1] == "Verse");
      // What refers to it finds it again
      CHECK(scene(1) == was);
      CHECK(held(f.launcher, was) == QStringList{"a"});
      CHECK(held(other, was) == QStringList{"elsewhere"});
    });
    CHECK(f.launcher.clips.size() == 2);
    (void)a;

    // In another document, without the names it has there
    auto elsewhere = score::test::new_document(f.pctx.app);
    REQUIRE(elsewhere);
    Fixture g{*elsewhere};
    g.clip(0, 0, "there");
    g.click(g.cell(-1, 0) - QPointF{20., 0.});
    const auto rows = g.launcher.rows().size();
    g.step("elsewhere", [&] { REQUIRE(g.grid.presenter->paste()); }, [&] {
      REQUIRE(g.launcher.rows().size() == rows + 1);
      CHECK(g.launcher.rows()[1].name == "Verse");
      REQUIRE(g.launcher.clips.size() == 2);
      CHECK(ossia::any_of(g.launcher.clips, [&](const auto& c) {
        return c.metadata().getName() == "a" && c.scene() == g.launcher.rows()[1].scene;
      }));
    });
  });
}

TEST_CASE("What is cut from the grid is pasted where it was", "[launcher][gui][keys][undo]")
{
  inFixture([](Fixture& f) {
    for(int i = 0; i < 3; i++)
      f.clip(i, i, "clip");
    const auto lanes = [&] {
      std::vector<QString> res;
      for(const auto& l : f.launcher.lanes())
        res.push_back(l.name);
      return res;
    };
    const auto scenes = [&] {
      std::vector<QString> res;
      for(const auto& r : f.launcher.rows())
        res.push_back(r.name);
      return res;
    };
    const auto lanesBefore = lanes();
    const auto scenesBefore = scenes();
    f.click(f.view.rect({1, -1}).topLeft() + QPointF{40., 10.});
    REQUIRE(f.grid.presenter->cut());
    REQUIRE(lanes().size() == 2);
    REQUIRE(f.grid.presenter->paste());
    CHECK(lanes() == lanesBefore);
    f.click(f.cell(-1, 0) - QPointF{20., 0.});
    REQUIRE(f.grid.presenter->cut());
    REQUIRE(scenes().size() == 2);
    REQUIRE(f.grid.presenter->paste());
    CHECK(scenes() == scenesBefore);
  });
}

TEST_CASE("Lanes are copied, cut and pasted whole", "[launcher][gui][keys][ports][undo]")
{
  inFixture([](Fixture& f) {
    dropProcess(f, "Gain", f.cell(0, 0));
    f.clip(0, 1, "second");
    f.clip(1, 0, "other");
    const auto lane = f.launcher.lanes()[0].id;
    {
      EditBuilder e{f.ctx};
      changeLane(e, f.launcher, lane, [&](Lane& l) {
        l.name = "Drums";
        l.gain = 0.5;
        l.ignoresScenes = true;
      });
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
    }
    CommandDispatcher<>{f.ctx.commandStack}.submit(f.launcher.lanePorts().makeAdd(
        lane, true, Process::PortType::Audio, "Drums Side"));
    // Its cable stays with the lane that is there
    dropProcess(f, "Gain", f.view.rect({0, -1}).topLeft() + QPointF{30., 8.});
    REQUIRE(f.launcher.lanePorts().find(lane, Process::PortType::Audio)->cables().size() == 1);
    const auto names = [](const Launcher::Model& l) {
      QStringList res;
      for(const auto& lane : l.lanes())
        res.push_back(Launcher::laneName(l.lanes(), lane));
      return res;
    };
    const auto ports = [](const Launcher::Model& l, const Id<Lane>& lane) {
      QStringList res;
      for(const auto p : l.lanePorts().inletsOf(lane))
        res.push_back(p->name());
      for(const auto p : l.lanePorts().of(lane))
        res.push_back(p->name());
      return res;
    };
    const auto start = names(f.launcher);
    const auto had = ports(f.launcher, lane);
    auto& out = *f.launcher.lanePorts().find(lane, Process::PortType::Audio);
    const QObject* const effect
        = out.cables().front().find(f.ctx).sink().find(f.ctx).parent();
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Process::SetPropagate{out, false});
    const bool propagated = false;
    CHECK(had.size() >= 2);
    CHECK(had.contains("Drums Side"));
    const auto check = [&](const Launcher::Model& l, int at) {
      REQUIRE(int(l.lanes().size()) > at);
      const auto& pasted = l.lanes()[at];
      CHECK(pasted.name == "Drums");
      CHECK(pasted.gain == 0.5);
      CHECK(pasted.ignoresScenes);
      CHECK(ports(l, pasted.id) == had);
      const auto audio = l.lanePorts().find(pasted.id, Process::PortType::Audio);
      REQUIRE(audio);
      if(&l == &f.launcher)
      {
        // To the same place
        REQUIRE(audio->cables().size() == 1);
        CHECK(audio->cables().front().find(l.context()).sink().find(l.context()).parent() == effect);
        CHECK(audio->propagate() == propagated);
      }
      else
      {
        // What it went to is not there: it is heard as a new lane is
        CHECK(audio->cables().empty());
        CHECK(audio->propagate());
      }
      int clips = 0;
      for(const auto& c : l.clips)
        if(c.lane() == pasted.id)
        {
          clips++;
          CHECK(l.at(pasted.id, c.scene()) == &c);
          const auto name = Launcher::indexOf(l, c).row;
          CHECK((c.metadata().getName() == "second") == (l.rows()[name].name == f.launcher.rows()[1].name));
        }
      CHECK(clips == 2);
    };
    const auto header = [](Fixture& f, int lane) {
      return f.view.rect({lane, -1}).topLeft() + QPointF{40., 10.};
    };

    f.click(header(f, 0));
    REQUIRE(f.grid.presenter->copy());
    f.click(header(f, 1));
    f.step("copied", [&] { REQUIRE(f.grid.presenter->paste()); }, [&] {
      CHECK(names(f.launcher).size() == start.size() + 1);
      check(f.launcher, 2);
      CHECK(f.view.cursorCell() == CellIndex{2, -1});
    });
    f.click(header(f, 0));
    f.step("cut", [&] { REQUIRE(f.grid.presenter->cut()); }, [&] {
      CHECK(names(f.launcher).size() == start.size() - 1);
      CHECK(f.launcher.clips.size() == 1);
      f.click(header(f, 0));
      REQUIRE(f.grid.presenter->paste());
      check(f.launcher, 1);
    });

    auto elsewhere = score::test::new_document(f.pctx.app);
    REQUIRE(elsewhere);
    Fixture g{*elsewhere};
    g.clip(0, 0, "there");
    g.click(header(g, 0));
    g.step("elsewhere", [&] { REQUIRE(g.grid.presenter->paste()); }, [&] {
      check(g.launcher, 1);
    });
  });
}

TEST_CASE("The scenes of a launcher that comes from elsewhere are added with their clips", "[launcher][gui][scenes][undo]")
{
  inFixture([](Fixture& f) {
    const Id<Process::Scene> kick{1}, bloom{2};
    {
      EditBuilder e{f.ctx};
      const auto lane = addLane(e, f.launcher), other = addLane(e, f.launcher);
      const auto add = [&](const Id<Lane>& l, const Id<Process::Scene>& s, const char* name) {
        e.create(f.launcher, l, s, TimeVal::fromMsecs(500.), [&](LauncherClip& c) {
          c.metadata().setName(name);
        });
      };
      add(lane, kick, "beat");
      add(lane, bloom, "pad");
      add(other, bloom, "drums");
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{e.finish()});
    }
    Process::SceneFollow names;
    names.names = {{kick, "Kick"}, {bloom, "Bloom"}};
    f.launcher.setSceneNames(names);
    f.launcher.clipsChanged();
    REQUIRE_FALSE(f.launcher.hasScenes());
    REQUIRE(f.launcher.rows().size() == 2);

    using Held = std::vector<std::pair<QString, QStringList>>;
    const auto held = [&] {
      Held res;
      for(const auto& row : f.launcher.rows())
      {
        auto& [name, clips] = res.emplace_back(row.name, QStringList{});
        for(const auto& c : f.launcher.clips)
          if(c.scene() == row.scene)
            clips.push_back(c.metadata().getName());
        clips.sort();
      }
      return res;
    };
    const Held all{{"Kick", {"beat"}}, {"Bloom", {"drums", "pad"}}};
    CHECK(held() == all);
    const auto check = [&] {
      CHECK(held() == all);
      REQUIRE(f.launcher.rows().size() == 2);
      for(const auto& row : f.launcher.rows())
        CHECK(row.known);
    };
    f.step("added", [&] {
      f.click(f.view.rect({-1, 1}).topLeft() + QPointF{8., 10.});
    }, [&] {
      check();
      f.doc.commandStack().undo();
      CHECK(held() == all);
      f.doc.commandStack().redo();
      check();
    });
    CHECK(held() == all);
    CHECK_FALSE(f.launcher.hasScenes());
  });
}

TEST_CASE("Cost of moving a lane", "[.benchmark][launcher][gui]")
{
  inFixture([](Fixture& f) {
    constexpr int lanes = 50, rows = 8;
    for(int i = 0; i < lanes; i++)
      for(int j = 0; j < rows; j++)
        f.clip(i, j, "clip", true);
    for(const auto& factory : f.ctx.app.interfaces<Process::ProcessFactoryList>())
      if(factory.prettyName() == "Arpeggiator")
        score::test::add_process(
            f.doc, score::uuids::toByteArray(factory.concreteKey().impl()), {});
    auto& itv = score::test::base_interval(f.doc);
    const auto cost = [](const char* what, int times, auto&& run) {
      std::vector<double> all;
      for(int i = 0; i < times; i++)
      {
        QElapsedTimer t;
        t.start();
        run(i);
        all.push_back(t.nsecsElapsed() / 1e6);
      }
      std::ranges::sort(all);
      std::printf(
          "BENCH %s: median %.3f ms, most %.3f ms\n", what, all[all.size() / 2], all.back());
      std::fflush(stdout);
    };
    for(const auto& l : std::vector{f.launcher.lanes()})
      for(const bool input : {false, true})
        CommandDispatcher<>{f.ctx.commandStack}.submit(f.launcher.lanePorts().makeAdd(
            l.id, input, Process::PortType::Midi, {}));
    // Each lane goes somewhere
    Process::ProcessModel* sink{};
    for(auto& p : itv.processes)
      if(p.inlets().size() && p.inlets().front()->type() == Process::PortType::Midi)
        sink = &p;
    {
      Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
      if(sink)
        for(const auto& l : f.launcher.lanes())
          if(auto o = f.launcher.lanePorts().find(l.id, Process::PortType::Midi))
            m.createCable(
                score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(f.doc), *o,
                *sink->inlets().front(), Process::CableType::ImmediateGlutton);
      m.commit();
    }
    std::printf(
        "BENCH %d lanes, %d clips, %d ports, cabled: %d\n", int(f.launcher.lanes().size()),
        int(f.launcher.clips.size()), int(f.launcher.lanePorts().outlets().size()), sink != nullptr);

    const auto id = [&](int i) { return f.launcher.lanes()[i % lanes].id; };
    cost("lane, preparing the edit", 50, [&](int i) {
      EditBuilder e{f.ctx};
      moveLane(e, f.launcher, id(i * 7), (i * 13) % lanes);
      (void)e.finish();
    });
    cost("lane, the whole command", 50, [&](int i) {
      EditBuilder e{f.ctx};
      moveLane(e, f.launcher, id(i * 7), (i * 13) % lanes);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
    });
    // Ports, tree, layout: what is left for the event loop
    cost("lane, the command and what follows it", 20, [&](int i) {
      EditBuilder e{f.ctx};
      moveLane(e, f.launcher, id(i * 7), (i * 13) % lanes);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
      QApplication::processEvents();
    });
    {
      auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
          f.ctx, {&f.launcher}, nullptr);
      REQUIRE(ws.size() == 1);
      const std::unique_ptr<QWidget> w{ws[0]};
      w->resize(300, 900);
      w->show();
      score::test::spin(100);
      const auto move = [&](int i) {
        EditBuilder e{f.ctx};
        moveLane(e, f.launcher, id(i * 7), (i * 13) % lanes);
        CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::EditLanes{e.finish()});
        QApplication::processEvents();
      };
      cost("lane, the same with the inspector of the launcher, first five", 5, move);
      cost("lane, the next 30", 30, move);
      cost("lane, the last five", 5, move);
    }
    cost("lane, its drawing", 50, [&](int i) {
      f.view.update();
      f.gv.viewport()->repaint();
    });
    cost("lane, undo", 25, [&](int) { f.doc.commandStack().undo(); });
    f.click(f.view.rect({0, -1}).topLeft() + QPointF{40., 10.});
    cost("lane, selecting", 20, [&](int i) {
      f.click(f.view.rect({i % 3, -1}).topLeft() + QPointF{40., 10.});
    });
    f.mouse(QEvent::MouseButtonPress, f.view.rect({0, -1}).topLeft() + QPointF{40., 10.});
    cost("lane, a move of the mouse", 40, [&](int i) {
      f.mouse(QEvent::MouseMove, {40., 60. + i * 5.});
    });
    f.mouse(QEvent::MouseButtonRelease, {40., 60. + 39 * 5.});
  });
}

TEST_CASE("What is pasted in another project keeps its sounds", "[launcher][gui][keys][files]")
{
  using score::test::TwoProjects;
  const bool whole = GENERATE(false, true);
  inFixture([=](Fixture& f) {
    const TwoProjects projects;
    projects.move(f.doc, "a");
    TwoProjects::add(f.doc, f.clip(0, 0, "drums").content());
    const auto header
        = [](Fixture& f) { return f.view.rect({0, -1}).topLeft() + QPointF{40., 10.}; };
    f.click(whole ? header(f) : f.cell(0, 0));
    REQUIRE(f.grid.presenter->copy());

    // In the same one it stays in the project
    f.click(whole ? header(f) : f.cell(1, 0));
    f.step("here", [&] { REQUIRE(f.grid.presenter->paste()); }, [&] {
      CHECK(
          TwoProjects::files(f.launcher)
          == QStringList{TwoProjects::sound, TwoProjects::sound});
    });

    auto elsewhere = score::test::new_document(f.pctx.app);
    REQUIRE(elsewhere);
    projects.move(*elsewhere, "b");
    Fixture g{*elsewhere};
    g.clip(0, 1, "there");
    g.click(whole ? header(g) : g.cell(0, 0));
    g.step("elsewhere", [&] { REQUIRE(g.grid.presenter->paste()); }, [&] {
      CHECK(TwoProjects::files(g.launcher) == QStringList{projects.file("a")});
    });
  });
}

TEST_CASE("The rings of a clip have the color of the messages of its states", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(0, 0, "a", true);
    f.mouse(QEvent::MouseMove, f.center(Spot::Lane, {1, -1}));
    const auto& skin = score::Skin::instance();
    const auto count = [&](const QColor& c) {
      const auto img = drawn(f, f.view.rect({0, 0}));
      int res = 0;
      for(int y = 0; y < 16; y++)
        for(int x = 0; x < img.width(); x++)
        {
          const auto a = img.pixelColor(x, y);
          res += std::abs(a.red() - c.red()) + std::abs(a.green() - c.green())
                     + std::abs(a.blue() - c.blue())
                 < 60;
        }
      return res;
    };
    const auto warning = skin.Warn2.color();
    REQUIRE(count(warning) == 0);
    auto& state = clip.clip().startState();
    const auto send = [&](const QString& address) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::AddMessagesToState{
              state, {State::Message{*State::parseAddressAccessor(address), 1.f}}});
      score::test::spin(100);
    };
    const auto light = count(Process::Style::instance().StateOutline().color());

    // Something that is there
    send("score:/play");
    CHECK(Scenario::messagesColor(state, f.ctx)
          == Process::Style::instance().StateOutline().color());
    CHECK(count(warning) == 0);
    CHECK(count(Process::Style::instance().StateOutline().color()) > light);

    send("score:/nowhere/at/all");
    CHECK(Scenario::messagesColor(state, f.ctx) == warning);
    CHECK(count(warning) > 4);
    f.doc.commandStack().undo();
    score::test::spin(100);
    CHECK(count(warning) == 0);
  });
}

TEST_CASE("The place of the keyboard has the border of what is selected", "[launcher][gui][selection]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    const auto light = score::Skin::instance().Light.main.brush.color().rgb();
    const auto edge = [&](CellIndex i) {
      const auto img = drawn(f, f.view.rect(i));
      int n = 0;
      for(int x = 0; x < img.width(); x++)
        for(int y = 0; y < 4; y++)
          n += img.pixel(x, y) == light;
      return n;
    };
    const CellIndex clip{0, 0}, empty{1, 1};
    f.click(f.view.rect(empty).center());
    REQUIRE(f.view.hasFocus());
    CHECK(bordered(f, f.view.rect(empty)));
    CHECK(edge(empty) == 0);
    CHECK_FALSE(bordered(f, f.view.rect(clip)));

    // Its content is shown, and it is not among what is selected
    f.click(f.view.rect(clip).center());
    CHECK(bordered(f, f.view.rect(clip)));
    // The keys are for it still, but it is not selected any more
    f.ctx.selectionStack.pushNewSelection({});
    REQUIRE(f.view.hasFocus());
    CHECK_FALSE(bordered(f, f.view.rect(clip)));
    CHECK(edge(clip) == 0);
    CHECK_FALSE(bordered(f, f.view.rect(empty)));
  });
}

TEST_CASE("A drop that replaces a clip has a dashed border", "[launcher][gui][drop][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(0, 0, "a");
    f.clip(1, 1, "b");
    const auto path = f.dir.filePath("one.wav");
    score::test::write_ramp_wav(path, 48000, 24000);
    QMimeData file;
    file.setUrls({QUrl::fromLocalFile(path)});
    const auto at
        = [&](CellIndex i) { return f.gv.mapFromScene(f.view.mapToScene(f.cell(i.lane, i.row))); };
    //! How many times the top edge of the cell goes from its line to a gap
    const auto dashes = [&](CellIndex i) {
      const auto img = drawn(f, f.view.rect(i));
      const auto line = img.pixel(2, 1);
      int n = 0;
      for(int x = 3; x < img.width() - 1; x++)
        n += img.pixel(x, 1) != line && img.pixel(x - 1, 1) == line;
      return n;
    };
    QDragEnterEvent enter{at({0, 0}), Qt::CopyAction, &file, Qt::LeftButton, {}};
    QApplication::sendEvent(f.gv.viewport(), &enter);
    for(const auto& [cell, replaces] :
        {std::pair{CellIndex{0, 0}, true}, std::pair{CellIndex{1, 0}, false},
         std::pair{CellIndex{1, 1}, true}})
    {
      CAPTURE(cell.lane, cell.row);
      QDragMoveEvent move{at(cell), Qt::CopyAction, &file, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &move);
      REQUIRE(f.view.ghosts() == std::vector<CellIndex>{cell});
      if(replaces)
      {
        CHECK(dashes(cell) > 4);
        f.shot("replaces");
      }
      else
        CHECK(dashes(cell) <= 1);
    }
    QDragLeaveEvent leave;
    QApplication::sendEvent(f.gv.viewport(), &leave);
  });
}

TEST_CASE("What adds a scene is as wide as the cells under it", "[launcher][gui]")
{
  inFixture([](Fixture& f) {
    const int scenes = GENERATE(1, 3, 6, 14);
    CAPTURE(scenes);
    for(int i = 0; i < scenes; i++)
      f.clip(0, i, QString::number(i));
    for(const double width : {500., 900., 1600.})
    {
      CAPTURE(width);
      f.view.setWidth(width);
      f.view.scrollBy({1e6, 0.});
      const auto add = f.view.rect(Spot::AddScene);
      const auto below = f.view.rect({0, scenes});
      CHECK(add.left() == below.left());
      CHECK(add.width() == below.width());
      CHECK(add.width() == f.view.rect({0, 0}).width());
    }
  });
}

TEST_CASE("The length of a clip is there while it is pointed at, in the time that score shows", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& settings = f.ctx.app.settings<Scenario::Settings::Model>();
    const bool bars = settings.getMeasureBars();
    auto& clip = f.clip(0, 0, "A name that has no room for all of its letters here");
    const auto cell = f.view.rect({0, 0});
    const QRectF end{cell.right() - 60., cell.top() + 14., 58., 18.};
    const auto away = [&] { f.mouse(QEvent::MouseMove, f.center(Spot::Lane, {1, -1})); };
    const auto letters = [&] { return drawn(f, cell.adjusted(2., 14., -62., -30.)); };
    CHECK(clip.clip().settings().length > TimeVal::zero());

    std::vector<QImage> shown;
    for(const bool musical : {true, false})
    {
      CAPTURE(musical);
      settings.setMeasureBars(musical);
      away();
      const auto rest = drawn(f, end);
      const auto name = letters();
      const auto place = f.view.nameRect({0, 0});
      f.mouse(QEvent::MouseMove, f.cell(0, 0));
      shown.push_back(drawn(f, end));
      CHECK(shown.back() != rest);
      f.shot(musical ? "length-bars" : "length-seconds");
      // Nothing else goes elsewhere
      CHECK(letters() == name);
      CHECK(f.view.nameRect({0, 0}) == place);
      away();
      CHECK(drawn(f, end) == rest);
    }
    CHECK(shown[0] != shown[1]);
    settings.setMeasureBars(bars);
  });
}

TEST_CASE("What stops something that plays is light blue everywhere", "[launcher][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(0, 0, "a");
    f.clip(1, 1, "b");
    const auto& grid = Process::GridStyle::instance();
    const auto check = [&](Spot spot, CellIndex i, bool playing) {
      const auto c = f.view.rect(spot, i).center();
      const auto img = drawn(f, {std::floor(c.x()) - 5., std::floor(c.y()) - 5., 11., 11.});
      const auto ground = img.pixelColor(10, 5);
      const auto on = grid.playing(ground);
      const auto off = spot == Spot::StopHere
                           ? score::Skin::instance().Gray.color()
                           : Process::iconColor(Process::IconState::Off, ground);
      const auto ink = img.pixelColor(5, 5);
      CAPTURE(i.lane, i.row, playing);
      CHECK(on.rgb() != off.rgb());
      CHECK(ink.rgb() == (playing ? on : off).rgb());
      CHECK(score::contrast(ink, ground) >= 2.);
    };
    f.mouse(QEvent::MouseMove, {Fixture::width - 3., Fixture::height - 3.});
    check(Spot::StopHere, {0, 1}, false);
    check(Spot::StopLane, {0, -1}, false);
    check(Spot::StopAll, {}, false);
    f.launcher.setStatus({{f.launcher.lanes()[0].id, {.playing = a.id()}}});
    f.shot("stops");
    check(Spot::StopClip, {0, 0}, true);
    check(Spot::StopLane, {0, -1}, true);
    check(Spot::StopAll, {}, true);
    check(Spot::StopHere, {0, 1}, true);
    // Nothing plays in this one
    check(Spot::StopLane, {1, -1}, false);
    check(Spot::StopHere, {1, 0}, false);
  });
}

TEST_CASE("An effect dropped after the lane of a launcher in a clip", "[launcher][gui][drop][undo]")
{
  inFixture([](Fixture& f) {
    const Scenario::IntervalModel* content{};
    {
      EditBuilder edit{f.ctx};
      const auto id = edit.create(
          f.track, TimeVal::zero(), TimeVal::fromMsecs(4000.), [](TrackClip&) { });
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{edit.finish()});
      content = &f.track.clips.at(id).content();
    }
    Launcher::Model* nested{};
    {
      Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
      nested = qobject_cast<Launcher::Model*>(m.createProcessInNewSlot(
          *content, Metadata<ConcreteKey_k, Launcher::Model>::get(), {}));
      m.commit();
    }
    REQUIRE(nested);
    if(nested->lanes().empty())
    {
      EditBuilder edit{f.ctx};
      Launcher::addLane(edit, *nested, 0);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::EditLanes{edit.finish()});
    }
    Layer layer{*nested, f.pctx, &f.root, 0., f.width, f.height};
    auto& view = static_cast<Launcher::View&>(*layer.view);
    f.view.hide();
    const auto lane = nested->lanes()[0].id;
    QMimeData gain;
    processMime(f, "Gain", gain);
    const auto drop = [&](QPointF pos) {
      const QPoint at = f.gv.mapFromScene(view.mapToScene(pos));
      QDragEnterEvent enter{at, Qt::CopyAction, &gain, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &enter);
      QDragMoveEvent move{at, Qt::CopyAction, &gain, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &move);
      QDropEvent ev{at, Qt::CopyAction, &gain, Qt::LeftButton, {}};
      QApplication::sendEvent(f.gv.viewport(), &ev);
      score::test::spin(30);
    };
    {
      // A clip with something that is heard, for the lane to have an outlet
      drop(view.rect({0, 0}).center());
      REQUIRE(nested->clips.size() == 1);
    }
    const auto outlet = nested->lanePorts().find(lane, Process::PortType::Audio);
    REQUIRE(outlet);
    if(outlet->cables().empty())
    {
      Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, f.ctx};
      REQUIRE(Dataflow::cableToOutputs(m, *outlet));
      m.commit();
    }
    REQUIRE(outlet->cables().size() == 1);
    const auto& outputs = outlet->cables()[0].find(f.ctx).sink().find(f.ctx);
    REQUIRE(Dataflow::isOfOutputs(outputs));

    const auto before = score::test::save_as_json(f.doc);
    drop(view.rect({0, -1}).topLeft() + QPointF{30., 8.});
    REQUIRE(outlet->cables().size() == 1);
    const auto effect
        = Process::parentProcess(&outlet->cables()[0].find(f.ctx).sink().find(f.ctx));
    REQUIRE(effect);
    CHECK(effect->parent() == content);
    REQUIRE(effect->outlets()[0]->cables().size() == 1);
    CHECK(&effect->outlets()[0]->cables()[0].find(f.ctx).sink().find(f.ctx) == &outputs);
    f.doc.commandStack().undo();
    CHECK(score::test::save_as_json(f.doc) == before);
    f.doc.commandStack().redo();
    CHECK(outlet->cables().size() == 1);
  });
}
