// The view of a track, driven with the events of the mouse and the keyboard:
// each gesture is one undo step, and gives back the document it started from.

#include <ossia/detail/algorithms.hpp>

#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Layer/LayerContextMenu.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/LiveTake.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Thumbnail.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/Rack/Slot/ResizeSlotVertically.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Document/Event/EventPresenter.hpp>
#include <Scenario/Document/Event/EventView.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Inspector/ObjectTree/ObjectItemModel.hpp>
#include <Scenario/Palette/Tool.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Document/State/StateView.hpp>
#include <Scenario/Document/TimeSync/TimeSyncPresenter.hpp>
#include <Scenario/Document/TimeSync/TimeSyncView.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>

#include <Clips/ClipRow.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/ClipLine.hpp>
#include <Clips/FadeLine.hpp>
#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Commands/DropContent.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Settings/ClipsSettings.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/Drop.hpp>
#include <Gfx/Video/Metadata.hpp>
#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <score/widgets/CollapsibleSection.hpp>
#include <score/widgets/FormColumns.hpp>
#include <Clips/Track/TrackLayer.hpp>
#include <Clips/Thumbnail.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessTreeView.hpp>
#include <Library/ProcessWidget.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/ProcessHost.hpp>
#include <Automation/AutomationModel.hpp>
#include <Curve/ApplicationPlugin.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Point/CurvePointModel.hpp>
#include <Curve/Point/CurvePointView.hpp>
#include <Curve/Segment/CurveSegmentData.hpp>
#include <Curve/Segment/CurveSegmentView.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Messages/MessagesModel.hpp>
#include <Media/WaveformSummary.hpp>
#include <Midi/MidiProcess.hpp>
#include <Patternist/PatternModel.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/Model.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>
#include <Clips/ClipGraphs.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/graphics/widgets/QGraphicsPixmapToggle.hpp>
#include <score/model/Skin.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <State/Address.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QUrl>

#include <qpa/qwindowsysteminterface.h>

#include <libremidi/writer.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstdio>
#include <functional>
#include <memory>
#include <sstream>
#include <Nodal/Ports.hpp>
#include <Nodal/PortsBlock.hpp>
#include <Nodal/Process.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Clipboard.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/ExposedPaint.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Movie.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>
#include <score_test/TwoProjects.hpp>

#include <cmath>

using namespace Clips;

namespace
{
TimeVal ms(double t)
{
  return TimeVal::fromMsecs(t);
}

//! A pixel is a millisecond.
struct TrackLayer
{
  static constexpr double height = 100.;

  Process::LayerView* view{};
  Process::LayerPresenter* presenter{};

  TrackLayer(
      Process::ProcessModel& track, const Process::Context& ctx, QGraphicsItem* parent, double y)
  {
    auto fact = ctx.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(track);
    REQUIRE(fact);
    view = fact->makeLayerView(track, ctx, parent);
    REQUIRE(view);
    view->setPos(0., y);
    presenter = fact->makeLayerPresenter(track, view, ctx, nullptr);
    REQUIRE(presenter);
    presenter->setHeight(height);
    presenter->setWidth(2000., 2000.);
    presenter->on_zoomRatioChanged(ms(1).impl);
  }
  ~TrackLayer()
  {
    delete presenter;
    delete view;
  }
};

struct Fixture
{
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  // The document's, for its focus: what is selected depends on it.
  const Process::Context& pctx{
      score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
          ->context()};
  QGraphicsScene scene;
  QGraphicsView gv{&scene};
  QGraphicsRectItem root{QRectF{0., 0., 2000., 500.}};
  Track::Model& track;
  Track::Model& other;
  TrackLayer a;
  TrackLayer b;

  static Track::Model& addTrack(score::Document& doc)
  {
    auto p = score::test::add_process(doc, "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2", {});
    REQUIRE(p);
    return static_cast<Track::Model&>(*p);
  }

  explicit Fixture(score::Document& d)
      : doc{d}
      , track{addTrack(d)}
      , other{addTrack(d)}
      , a{track, pctx, &root, 0.}
      , b{other, pctx, &root, 100.}
  {
    scene.addItem(&root);
  }
  ~Fixture() { scene.removeItem(&root); }

  TrackClip& clip(double start, double length) { return clip(track, start, length); }
  TrackClip& clip(Track::Model& on, double start, double length)
  {
    EditBuilder edit{ctx};
    const auto id = edit.create(on, ms(start), ms(length));
    CommandDispatcher<>{ctx.commandStack}.submit(new Command::AddClips{edit.finish()});
    return on.clips.at(id);
  }

  //! As Qt says it is held to those who ask
  static void hold(Qt::Key key, bool held)
  {
    const auto mod = key == Qt::Key_Control ? Qt::ControlModifier : Qt::ShiftModifier;
    QWindowSystemInterface::handleKeyEvent(
        nullptr, held ? QEvent::KeyPress : QEvent::KeyRelease, key,
        held ? mod : Qt::NoModifier);
    QWindowSystemInterface::flushWindowSystemEvents();
  }

  //! What gets the events
  Process::LayerView* on{a.view};
  void mouse(QEvent::Type t, QPointF pos, QPointF down)
  {
    auto item = on;
    QGraphicsSceneMouseEvent ev{t};
    ev.setButton(Qt::LeftButton);
    ev.setModifiers(Qt::NoModifier);
    ev.setButtons(t == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
    ev.setPos(pos);
    ev.setScenePos(item->mapToScene(pos));
    ev.setButtonDownPos(Qt::LeftButton, down);
    ev.setButtonDownScenePos(Qt::LeftButton, item->mapToScene(down));
    ev.setScreenPos(item->mapToScene(pos).toPoint());
    ev.setButtonDownScreenPos(Qt::LeftButton, item->mapToScene(down).toPoint());
    scene.sendEvent(item, &ev);
    // The focus follows from the event loop.
    QApplication::processEvents();
  }
  void click(QPointF pos)
  {
    mouse(QEvent::GraphicsSceneMousePress, pos, pos);
    mouse(QEvent::GraphicsSceneMouseRelease, pos, pos);
  }
  void drag(QPointF from, QPointF to)
  {
    mouse(QEvent::GraphicsSceneMousePress, from, from);
    mouse(QEvent::GraphicsSceneMouseMove, (from + to) / 2., from);
    mouse(QEvent::GraphicsSceneMouseMove, to, from);
    mouse(QEvent::GraphicsSceneMouseRelease, to, from);
  }
  void doubleClick(QPointF pos)
  {
    click(pos);
    mouse(QEvent::GraphicsSceneMouseDoubleClick, pos, pos);
    mouse(QEvent::GraphicsSceneMouseRelease, pos, pos);
  }
  void key(int k, Qt::KeyboardModifiers mods = Qt::NoModifier)
  {
    // As the view gets it: what is not accepted there goes to the shortcuts
    QKeyEvent shortcut{QEvent::ShortcutOverride, k, mods};
    shortcut.ignore();
    scene.sendEvent(on, &shortcut);
    if(k != Qt::Key_Escape)
      CHECK(shortcut.isAccepted());
    QKeyEvent ev{QEvent::KeyPress, k, mods};
    scene.sendEvent(on, &ev);
  }
  QImage draw()
  {
    QApplication::processEvents();
    QImage img{2000, 100, QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    QPainter p{&img};
    scene.render(&p, QRectF{0., 0., 2000., 100.}, QRectF{0., 0., 2000., 100.});
    return img;
  }
  void hover(QPointF pos)
  {
    QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverMove};
    ev.setPos(pos);
    scene.sendEvent(on, &ev);
  }
  void leave()
  {
    QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverLeave};
    scene.sendEvent(on, &ev);
  }
  //! Types over what is edited, and validates.
  void type(QGraphicsItem& in, const QString& text)
  {
    QLineEdit* line{};
    for(auto child : in.childItems())
      if(auto editor = dynamic_cast<Process::TextEditor*>(child))
        line = &editor->line();
    REQUIRE(line);
    line->setText(text);
    line->returnPressed();
    score::test::spin(50);
  }

  //! Undoing the first name something is given leaves it marked as named.
  QByteArray saved() const
  {
    return QByteArray{score::test::save_as_json(doc)}.replace(
        "\"Touched\":true", "\"Touched\":false");
  }

  //! Runs a gesture: a single step, undone to the byte.
  template <typename F, typename C>
  void step(const char* what, F&& gesture, C&& check)
  {
    INFO(what);
    const auto before = saved();
    const auto index = doc.commandStack().currentIndex();
    gesture();
    // The inspector of what is selected ends to be made
    QApplication::processEvents();
    CHECK(doc.commandStack().currentIndex() == index + 1);
    check();
    while(doc.commandStack().currentIndex() > index)
      doc.commandStack().undo();
    CHECK(saved() == before);
  }
};

template <typename F>
void inFixture(F&& f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    // Where the mouse goes, off the bars
    ctx.settings<Scenario::Settings::Model>().setMagneticMeasures(false);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture fix{*doc};
    f(fix);
  });
}

bool near(TimeVal t, double expected)
{
  // The grid may attract it by some pixels.
  return std::abs(t.msec() - expected) <= 10.;
}
}

TEST_CASE("Gestures on the clips of a track", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    auto& d = f.clip(700, 200);
    const auto pc = c.placement();

    f.step("move", [&] { f.drag({300, 50}, {337, 50}); }, [&] {
      CHECK(near(c.start(), 237));
      CHECK(c.clip().settings().length == pc.settings.length);
    });
    // Its end goes on the start of the other one
    f.step("snap", [&] { f.drag({300, 50}, {495, 50}); }, [&] {
      CHECK(c.end() == d.start());
    });
    f.step("trim the start", [&] { f.drag({201, 50}, {261, 50}); }, [&] {
      CHECK(near(c.start(), 260));
      CHECK(c.end() == pc.end());
      CHECK(c.clip().settings().contentStart == c.start() - pc.start);
      CHECK(c.clip().contentDuration() == ms(300));
    });
    f.step("trim the end", [&] { f.drag({499, 50}, {440, 50}); }, [&] {
      CHECK(c.start() == pc.start);
      CHECK(near(c.end(), 440));
      CHECK(c.clip().contentDuration() == ms(300));
    });
    // The whole of the square which is drawn takes it, and the bars at the sides
    f.step("fade in, from the side of its handle", [&] { f.drag({212, 21}, {272, 21}); },
           [&] { CHECK(near(c.clip().settings().fadeIn, 60)); });
    f.step("trim, from the side of its handle", [&] { f.drag({205, 50}, {265, 50}); },
           [&] { CHECK(near(c.start(), 260)); });
    f.step("fade in", [&] { f.drag({207, 17}, {267, 17}); }, [&] {
      CHECK(near(c.clip().settings().fadeIn, 60));
      CHECK(c.start() == pc.start);
    });
    f.step("fade out", [&] { f.drag({493, 17}, {443, 17}); }, [&] {
      CHECK(near(c.clip().settings().fadeOut, 50));
    });
    f.step("to another track", [&] { f.drag({300, 50}, {337, 150}); }, [&] {
      CHECK(f.track.clips.size() == 1);
      REQUIRE(f.other.clips.size() == 1);
      CHECK(near(f.other.clips.begin()->start(), 237));
    });
  });
}

TEST_CASE("The fades of a clip that was cut", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 600);
    auto p = c.placement();
    p.settings.fadeIn = p.settings.fadeOut = ms(300);
    EditBuilder place{f.ctx};
    place.place(c, p);
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::FadeClips{place.finish()});
    f.click({1500, 50});

    // Where the line is in a column: what is above is not heard
    const auto line = [](const QImage& img, int x) {
      int y = 18;
      while(y < 98 && img.pixel(x, y) != img.pixel(x, 98))
        y++;
      return y;
    };
    const int columns[]{240, 270, 330, 360, 420, 460, 560, 600, 660, 690, 740, 770};
    const auto whole = f.draw();
    std::vector<int> before;
    for(int x : columns)
      before.push_back(line(whole, x));
    CHECK(before.front() > before[5]);
    CHECK(before.back() > before[6]);

    for(double at : {300., 700.})
    {
      EditBuilder edit{f.ctx};
      const auto clips = f.track.clipsByDate();
      REQUIRE(split(edit, f.track, clips.back()->id(), ms(at)));
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SplitClips{edit.finish()});
    }
    const auto clips = f.track.clipsByDate();
    REQUIRE(clips.size() == 3);
    f.click({1500, 50});
    const auto cut = f.draw();
    for(std::size_t i = 0; i < before.size(); i++)
    {
      CAPTURE(columns[i]);
      CHECK(std::abs(line(cut, columns[i]) - before[i]) <= 1);
    }

    const auto settings = [&](int i) -> const ClipSettings& {
      return clips[i]->clip().settings();
    };
    CHECK(near(settings(0).fadeInAfter, 200));
    f.step("the handle of the first part", [&] { f.drag({300, 72}, {250, 72}); }, [&] {
      CHECK(near(settings(0).fadeIn, 50));
      CHECK(settings(0).fadeInAfter == TimeVal::zero());
    });
    CHECK(near(settings(1).fadeInBefore, 100));
    f.step("the one of the middle", [&] { f.drag({500, 17}, {450, 17}); }, [&] {
      CHECK(near(settings(1).fadeIn, 150));
      CHECK(settings(1).fadeInBefore == TimeVal::zero());
      CHECK(near(settings(1).fadeOutAfter, 100));
    });
    CHECK(near(settings(2).fadeOutBefore, 200));
    f.step("the one of the last", [&] { f.drag({700, 72}, {740, 72}); }, [&] {
      CHECK(near(settings(2).fadeOut, 60));
      CHECK(settings(2).fadeOutBefore == TimeVal::zero());
    });
  });
}

TEST_CASE("The name of a clip stays in the slot with a start offset", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(0, 1000);
    const auto text = clip.metadata().getName();
    const auto loop = static_cast<Track::View&>(*f.a.view).loopRect(clip);
    REQUIRE(!loop.isEmpty());
    QGraphicsRectItem slot{QRectF{0., 0., 1500., 100.}, &f.root};
    slot.setPen(Qt::NoPen);
    slot.setFlag(QGraphicsItem::ItemClipsChildrenToShape);
    f.a.view->setParentItem(&slot);
    const auto whole = f.draw();
    f.a.view->setPos(-300., 0.);
    const auto shifted = f.draw();
    f.a.view->setParentItem(&f.root);

    // The full, unelided title on an empty part of the same strip. The loop
    // scrolls out; the letters move from beside it to the left inset of the slot.
    const auto blank = whole.copy(400, 0, 200, 13);
    auto expected = blank;
    {
      QPainter p{&expected};
      const auto& skin = score::Skin::instance();
      p.setFont(skin.Medium7Pt);
      p.setPen(skin.Light.main.pen_cosmetic);
      const auto at = score::textIn(
          p.font(), p.deviceTransform(), QRectF{expected.rect()}, Qt::AlignLeft, text);
      p.drawText(at, text);
    }
    REQUIRE(expected != blank);
    const auto title = whole.copy(int(loop.right()) + 2, 0, 200, 13);
    CHECK(title == expected);
    CHECK(shifted.copy(3, 0, 200, 13) == title);
    int letters = 0;
    for(int y = 0; y < title.height(); y++)
      for(int x = 0; x < title.width(); x++)
        letters += score::contrast(title.pixelColor(x, y), blank.pixelColor(x, y)) >= 4.;
    CHECK(letters > 10);
  });
}

TEST_CASE("A clip of values alone has no fade", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    CHECK(c.clip().canFade());
    const auto inspector = [&](QList<const IdentifiedObjectAbstract*> of = {}) {
      if(of.empty())
        of.push_back(&c);
      auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
          f.ctx, of, nullptr);
      REQUIRE(widgets.size() == 1);
      return std::unique_ptr<QWidget>{widgets[0]};
    };
    const auto labels = [](const QWidget& w) {
      int n = 0;
      for(auto label : w.findChildren<QLabel*>())
        n += label->isVisibleTo(&w)
             && QStringList{"Fade in", "Fade out", "Volume", "Audio Out"}.contains(label->text());
      return n;
    };
    const auto shown = inspector();
    CHECK(labels(*shown) == 3);

    CommandDispatcher<>{f.ctx.commandStack}
        .submit<Scenario::Command::AddOnlyProcessToInterval>(
            c.content(),
            UuidKey<Process::ProcessModel>{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"},
            QString{}, QPointF{});
    REQUIRE(!score::test::played_by(c.content()).empty());
    CHECK(!c.clip().canFade());
    CHECK(labels(*shown) == 0);
    CHECK(labels(*inspector()) == 0);
    auto& d = f.clip(700, 200);
    CHECK(labels(*inspector({&c, &d})) == 3);
    const auto both = inspector({&c, &d});
    CommandDispatcher<>{f.ctx.commandStack}
        .submit<Scenario::Command::AddOnlyProcessToInterval>(
            d.content(),
            UuidKey<Process::ProcessModel>{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"},
            QString{}, QPointF{});
    CHECK(labels(*both) == 0);
    f.doc.commandStack().undo();
    CHECK(labels(*both) == 3);
    {
      const auto plain = f.draw();
      auto p = c.placement();
      p.settings.fadeIn = p.settings.fadeOut = ms(100);
      EditBuilder edit{f.ctx};
      edit.place(c, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::FadeClips{edit.finish()});
      REQUIRE(near(c.clip().settings().fadeIn, 100));
      CHECK(f.draw() == plain);
      f.doc.commandStack().undo();
    }
    // Its title moves it there
    f.step("no fade", [&] { f.drag({210, 17}, {270, 17}); }, [&] {
      CHECK(c.clip().settings().fadeIn == TimeVal::zero());
      CHECK(near(c.start(), 260));
    });

    CommandDispatcher<>{f.ctx.commandStack}
        .submit<Scenario::Command::AddOnlyProcessToInterval>(
            c.content(), Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(),
            QString{}, QPointF{});
    CHECK(c.clip().canFade());
    CHECK(labels(*shown) == 3);
  });
}

TEST_CASE("Clips that cannot fade are not crossfaded", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(200, 300);
    auto& b = f.clip(400, 300);
    auto& c = f.clip(600, 300);
    for(auto clip : {&b, &c})
      CommandDispatcher<>{f.ctx.commandStack}
          .submit<Scenario::Command::AddOnlyProcessToInterval>(
              clip->content(),
              UuidKey<Process::ProcessModel>{"6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b"},
              QString{}, QPointF{});
    REQUIRE(a.clip().canFade());
    REQUIRE(!b.clip().canFade());
    const auto edits = [&](const ClipIds& ids) {
      EditBuilder edit{f.ctx};
      crossfade(edit, f.track, ids);
      return !edit.finish().empty();
    };
    CHECK(!edits({b.id(), c.id()}));
    CHECK(!edits({a.id(), b.id()}));
    auto& d = f.clip(450, 300);
    CHECK(edits({a.id(), d.id()}));
    CHECK(edits({a.id(), b.id(), d.id()}));
  });
}

TEST_CASE("Clips of notes are not crossfaded", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(200, 300);
    auto& b = f.clip(400, 300);
    const auto add = [&](TrackClip& c, const auto& key) {
      CommandDispatcher<>{f.ctx.commandStack}
          .submit<Scenario::Command::AddOnlyProcessToInterval>(
              c.content(), key, QString{}, QPointF{});
    };
    for(auto clip : {&a, &b})
      add(*clip, Metadata<ConcreteKey_k, Midi::ProcessModel>::get());
    const auto edits = [&] {
      EditBuilder edit{f.ctx};
      crossfade(edit, f.track, {a.id(), b.id()});
      return !edit.finish().empty();
    };
    CHECK(!a.clip().canFade());
    CHECK(!edits());
    // Such as an instrument that they play
    for(auto clip : {&a, &b})
      add(*clip, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get());
    CHECK(a.clip().canFade());
    CHECK(edits());
  });
}

TEST_CASE("Clips go on the bars", "[clips][gui][snap]")
{
  inFixture([](Fixture& f) {
    auto& settings = f.ctx.app.settings<Scenario::Settings::Model>();
    settings.setMeasureBars(true);
    settings.setMagneticMeasures(true);
    // At 120 the second quarter is at 500 ms, the second bar at 2000
    auto& c = f.clip(200, 330);

    f.step("move", [&] { f.drag({300, 50}, {603, 50}); }, [&] {
      CHECK(c.start() == ms(500));
      CHECK(c.clip().settings().length == ms(330));
    });
    f.step("trim", [&] { f.drag({529, 50}, {1002, 50}); }, [&] {
      CHECK(c.start() == ms(200));
      CHECK(c.end() == ms(1000));
    });
    f.click({300, 50});
    REQUIRE(f.a.presenter->copy());
    QGraphicsSceneHoverEvent over{QEvent::GraphicsSceneHoverMove};
    over.setPos({1503, 50});
    f.scene.sendEvent(f.a.view, &over);
    f.step("paste, as the shortcut does", [&] {
      f.hold(Qt::Key_Control, true);
      f.a.presenter->paste();
      f.hold(Qt::Key_Control, false);
    }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      CHECK(f.track.clipsByDate()[1]->start() == ms(1500));
    });
    f.step("copy", [&] {
      f.hold(Qt::Key_Control, true);
      f.drag({300, 50}, {1103, 50});
      f.hold(Qt::Key_Control, false);
    }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      CHECK(f.track.clipsByDate()[1]->start() == ms(1000));
    });
    // A clip that is near wins
    auto& d = f.clip(1007, 200);
    f.step("next to a clip", [&] { f.drag({300, 50}, {1307, 50}); }, [&] {
      CHECK(c.start() == d.end());
    });

    QTemporaryDir dir;
    const auto one = dir.filePath("one.wav");
    score::test::write_ramp_wav(one, 48000, 4800);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(one)});
    f.step("drop", [&] {
      QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
      ev.setMimeData(&mime);
      ev.setPos({503, 50});
      ev.setScenePos({503, 50});
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      f.scene.sendEvent(f.a.view, &ev);
    }, [&] {
      REQUIRE(f.track.clips.size() == 3);
      CHECK(f.track.clipsByDate()[1]->start() == ms(500));
    });
  });
}

TEST_CASE("The keyboard and the clipboard act on the selected clips", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    f.clip(700, 200);

    f.click({350, 50});
    CHECK(c.selection.get());
    f.step("mute", [&] { f.key(Qt::Key_M); }, [&] { CHECK(c.muted()); });
    f.step("split", [&] { f.key(Qt::Key_S); }, [&] {
      REQUIRE(f.track.clips.size() == 3);
      CHECK(near(c.end(), 350));
    });
    CHECK(f.track.clips.size() == 2);

    // A drag on nothing takes what it touches
    f.click({1500, 50});
    CHECK(!c.selection.get());
    f.drag({600, 20}, {100, 80});
    CHECK(c.selection.get());

    REQUIRE(f.a.presenter->copy());
    f.step("remove", [&] { f.a.presenter->remove(); }, [&] {
      CHECK(f.track.clips.size() == 1);
    });
    f.step("paste", [&] { f.a.presenter->paste(); }, [&] {
      CHECK(f.track.clips.size() == 3);
    });
    f.a.presenter->selectAll();
    f.step("remove all", [&] { f.a.presenter->remove(); }, [&] {
      CHECK(f.track.clips.size() == 0);
    });
  });
}

TEST_CASE("Clips come and go under the mouse", "[clips][gui][undo]")
{
  inFixture([](Fixture& f) {
    // With something inside, and messages at their ends
    const auto fill = [&](TrackClip& c) {
      CommandDispatcher<> d{f.ctx.commandStack};
      d.submit<Scenario::Command::AddOnlyProcessToInterval>(
          c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), QString{},
          QPointF{});
      for(auto* state : {&c.clip().startState(), &c.clip().endState()})
        d.submit(new Scenario::Command::AddMessagesToState{
            *state, {State::Message{*State::parseAddressAccessor("dev:/a"), 1.f}}});
      return c.id();
    };
    const auto a = fill(f.clip(200, 300));
    const auto b = fill(f.clip(450, 300));
    const auto both = [&] {
      f.ctx.selectionStack.pushNewSelection({&f.track.clips.at(a), &f.track.clips.at(b)});
      QApplication::processEvents();
    };
    const std::vector<std::pair<const char*, std::function<void()>>> edits{
        {"split", [&] { f.key(Qt::Key_S); }},
        {"split anywhere", [&] { f.key(Qt::Key_S, Qt::ShiftModifier); }},
        {"duplicate", [&] { f.key(Qt::Key_D, Qt::ControlModifier); }},
        {"cut", [&] { CHECK(f.a.presenter->cut()); }},
        {"paste", [&] {
           REQUIRE(f.a.presenter->copy());
           CHECK(f.a.presenter->paste());
         }},
        {"mute", [&] { f.key(Qt::Key_M); }},
        {"loop", [&] { f.key(Qt::Key_L); }},
        {"remove", [&] { CHECK(f.a.presenter->remove()); }}};
    for(const double x : {250., 470., 600., 1000.})
      for(const auto& [name, edit] : edits)
      {
        CAPTURE(x, name);
        const auto before = f.saved();
        const auto index = f.doc.commandStack().currentIndex();
        both();
        f.hover({x, 50});
        edit();
        const auto after = f.saved();
        const auto last = f.doc.commandStack().currentIndex();
        f.hover({x + 5., 50});
        for(int i = 0; i < 2; i++)
        {
          while(f.doc.commandStack().currentIndex() > index)
            f.doc.commandStack().undo();
          CHECK((f.saved() == before));
          f.hover({x, 50});
          while(f.doc.commandStack().currentIndex() < last)
            f.doc.commandStack().redo();
          CHECK((f.saved() == after));
          f.hover({x + 5., 50});
        }
        while(f.doc.commandStack().currentIndex() > index)
          f.doc.commandStack().undo();
        f.draw();
      }
  });
}

TEST_CASE("An abandoned gesture leaves nothing", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    const auto before = score::test::save_as_json(f.doc);
    const auto index = f.doc.commandStack().currentIndex();
    f.mouse(QEvent::GraphicsSceneMousePress, {300, 50}, {300, 50});
    f.mouse(QEvent::GraphicsSceneMouseMove, {400, 50}, {300, 50});
    CHECK(near(c.start(), 300));
    f.key(Qt::Key_Escape);
    CHECK(c.start() == ms(200));
    f.mouse(QEvent::GraphicsSceneMouseRelease, {400, 50}, {300, 50});
    CHECK(f.doc.commandStack().currentIndex() == index);
    CHECK(score::test::save_as_json(f.doc) == before);
  });
}

TEST_CASE("Nothing else is edited while a clip is dragged", "[clips][gui][gesture]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    auto& d = f.clip(700, 200);
    f.click({350, 50});
    REQUIRE(f.a.presenter->copy());
    auto& stack = f.doc.commandStack();
    const auto press = [&] {
      f.mouse(QEvent::GraphicsSceneMousePress, {300, 50}, {300, 50});
      f.mouse(QEvent::GraphicsSceneMouseMove, {400, 50}, {300, 50});
      CHECK(near(c.start(), 300));
    };
    const auto release = [&] {
      f.mouse(QEvent::GraphicsSceneMouseMove, {410, 50}, {300, 50});
      f.mouse(QEvent::GraphicsSceneMouseRelease, {410, 50}, {300, 50});
    };

    SECTION("by its keys and actions")
    {
      const std::vector<std::pair<const char*, std::function<void()>>> actions{
          {"split", [&] { f.key(Qt::Key_S); }},
          {"mute", [&] { f.key(Qt::Key_M); }},
          {"loop", [&] { f.key(Qt::Key_L); }},
          {"duplicate", [&] { f.key(Qt::Key_D, Qt::ControlModifier); }},
          {"cut", [&] { CHECK(f.a.presenter->cut()); }},
          {"paste", [&] { CHECK(f.a.presenter->paste()); }},
          {"remove", [&] { CHECK(f.a.presenter->remove()); }},
          {"select all", [&] { CHECK(f.a.presenter->selectAll()); }}};
      for(const auto& [name, act] : actions)
        f.step(name, [&] {
          press();
          act();
          release();
        }, [&] {
          CHECK(f.track.clips.size() == 2);
          CHECK(near(c.start(), 310));
          CHECK(!c.muted());
          CHECK(!d.selection.get());
        });
    }
    SECTION("undoing undoes the drag, which ends")
    {
      const auto index = stack.currentIndex();
      press();
      stack.undo();
      CHECK(c.start() == ms(200));
      release();
      CHECK(c.start() == ms(200));
      CHECK(stack.currentIndex() == index);
      stack.redo();
      CHECK(near(c.start(), 300));
    }
    SECTION("what comes from elsewhere is after it in the history")
    {
      const auto before = f.saved();
      const auto index = stack.currentIndex();
      press();
      EditBuilder edit{f.ctx};
      REQUIRE(split(edit, f.track, c.id(), ms(450)));
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SplitClips{edit.finish()});
      release();
      CHECK(stack.currentIndex() == index + 2);
      CHECK(near(c.start(), 300));
      stack.undo();
      stack.undo();
      CHECK(f.saved() == before);
    }
    SECTION("losing the mouse")
    {
      const auto index = stack.currentIndex();
      press();
      QEvent ungrab{QEvent::UngrabMouse};
      f.scene.sendEvent(f.on, &ungrab);
      CHECK(c.start() == ms(200));
      release();
      CHECK(c.start() == ms(200));
      CHECK(stack.currentIndex() == index);
    }
    SECTION("closing the view")
    {
      const auto before = f.saved();
      const auto index = stack.currentIndex();
      press();
      delete std::exchange(f.a.presenter, nullptr);
      CHECK(near(c.start(), 300));
      CHECK(stack.currentIndex() == index + 1);
      stack.undo();
      CHECK(f.saved() == before);
    }
  });
}

TEST_CASE("What a drag of clips causes is a part of it", "[clips][gui][gesture]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    auto& d = f.clip(700, 200);
    auto& e = f.clip(f.other, 100, 200);
    auto& stack = f.doc.commandStack();

    const auto place = [&](TrackClip& clip, auto change) {
      EditBuilder edit{f.ctx};
      auto p = clip.placement();
      change(p);
      edit.place(clip, p);
      if(auto done = edit.finish(); !done.empty())
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            new Command::TrimClips{std::move(done)});
    };
    const auto other = d.id();
    const auto removeOther = [&] {
      const auto it = f.track.clips.find(other);
      if(it == f.track.clips.end())
        return;
      EditBuilder edit{f.ctx};
      edit.remove(*it);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::RemoveClips{edit.finish()});
    };
    const std::vector<std::pair<const char*, std::function<void()>>> reactions{
        {"another clip follows",
         [&] { place(e, [&](Placement& p) { p.start = c.start() + ms(1000); }); }},
        {"one that the drag then covers changes",
         [&] { place(f.track.clips.at(other), [](Placement& p) { p.muted = !p.muted; }); }},
        {"one that the drag then covers goes away", removeOther},
        {"one goes away as the drag covers it",
         [&] {
      if(c.end() > ms(750))
        removeOther();
         }},
        {"the dragged clip is corrected",
         [&] {
      place(c, [](Placement& p) { p.settings.fadeIn = p.start.msec() > 350 ? ms(20) : ms(10); });
         }}};
    const int which = GENERATE(0, 1, 2, 3, 4);
    const bool cancels = GENERATE(false, true);
    const auto& [name, react] = reactions[which];
    INFO(name << (cancels ? ", cancelled" : ""));

    bool reacting{};
    const auto reaction = QObject::connect(
        &c, &TrackClip::placementChanged, f.a.presenter, [&, react = react] {
      if(stack.currentIndex() < 0 || std::exchange(reacting, true))
        return;
      react();
      reacting = false;
    });

    const auto before = f.saved();
    const auto index = stack.currentIndex();
    f.mouse(QEvent::GraphicsSceneMousePress, {300, 50}, {300, 50});
    for(double x : {350., 400., 500., 650., 660., 670.})
      f.mouse(QEvent::GraphicsSceneMouseMove, {x, 50}, {300, 50});
    CHECK(near(c.start(), 570));
    CHECK(stack.currentIndex() == index);
    if(cancels)
      f.key(Qt::Key_Escape);
    f.mouse(QEvent::GraphicsSceneMouseRelease, {670, 50}, {300, 50});
    const auto after = f.saved();

    if(cancels)
    {
      CHECK(stack.currentIndex() == index);
      CHECK(after == before);
      return;
    }
    CHECK(near(c.start(), 570));
    REQUIRE(stack.currentIndex() == index + 1);
    for(int i = 0; i < 2; i++)
    {
      stack.undo();
      CHECK(f.saved() == before);
      stack.redo();
      CHECK(f.saved() == after);
    }
    QObject::disconnect(reaction);
  });
}

TEST_CASE("A drag of clips may close its own track", "[clips][gui][gesture]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    auto& stack = f.doc.commandStack();
    const auto before = f.saved();
    const auto index = stack.currentIndex();
    QObject::connect(&c, &TrackClip::placementChanged, f.a.presenter, [&] {
      delete std::exchange(f.a.presenter, nullptr);
    });
    f.mouse(QEvent::GraphicsSceneMousePress, {300, 50}, {300, 50});
    f.mouse(QEvent::GraphicsSceneMouseMove, {400, 50}, {300, 50});
    REQUIRE(!f.a.presenter);
    CHECK(near(c.start(), 300));
    CHECK(stack.currentIndex() == index + 1);
    stack.undo();
    CHECK(f.saved() == before);
  });
}

TEST_CASE("Only the left button opens and makes clips", "[clips][gui][gesture]")
{
  inFixture([](Fixture& f) {
    const auto button = GENERATE(Qt::MiddleButton, Qt::RightButton);
    QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMouseDoubleClick};
    ev.setButton(button);
    ev.setButtons(button);
    ev.setPos({300, 50});
    ev.setScenePos({300, 50});
    f.scene.sendEvent(f.on, &ev);
    score::test::spin(20);
    CHECK(f.track.clips.size() == 0);
  });
}

namespace
{
struct CountedMime final : QMimeData
{
  mutable int read{};
  QVariant retrieveData(const QString& type, QMetaType t) const override
  {
    read++;
    return QMimeData::retrieveData(type, t);
  }
};
}

TEST_CASE("A preset is read once while it is dragged", "[clips][launcher][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& launcher = *score::test::add_process(
        f.doc,
        score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Launcher::Model>::get().impl()),
        {});
    TrackLayer grid{launcher, f.pctx, &f.root, 200.};
    const bool ofTrack = GENERATE(true, false);
    Process::LayerView* view = ofTrack ? f.a.view : grid.view;
    const Process::ProcessModel& process = ofTrack ? f.track : launcher;
    CountedMime mime;
    mime.setData(score::mime::processpreset(), process.savePreset().toJson());
    const auto send = [&](QEvent::Type t) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos({300, 50});
      ev.setScenePos(view->mapToScene(QPointF{300, 50}));
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      f.scene.sendEvent(view, &ev);
    };
    send(QEvent::GraphicsSceneDragEnter);
    CHECK(mime.read > 0);
    mime.read = 0;
    for(int i = 0; i < 5; i++)
      send(QEvent::GraphicsSceneDragMove);
    CHECK(mime.read == 0);
    send(QEvent::GraphicsSceneDragLeave);
  });
}

TEST_CASE("Nothing asks how to read a data file while it is dragged", "[clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    const auto file = dir.filePath("points.csv");
    score::test::write_file(file, "a,b\n1,2\n3,4\n");
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    const auto send = [&](QEvent::Type t) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos({300, 50});
      ev.setScenePos(f.a.view->mapToScene(QPointF{300, 50}));
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      f.scene.sendEvent(f.a.view, &ev);
    };
    bool asked = false;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, [&] {
      if(auto dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
      {
        asked = true;
        dialog->reject();
      }
    });
    watch.start(20);
    send(QEvent::GraphicsSceneDragEnter);
    send(QEvent::GraphicsSceneDragMove);
    // Long enough for the length of the file to be looked for
    score::test::spin(200);
    send(QEvent::GraphicsSceneDragMove);
    score::test::spin(100);
    CHECK_FALSE(asked);
    send(QEvent::GraphicsSceneDragLeave);
  });
}

TEST_CASE("What is dragged is as long wherever it is over the track", "[clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 400);
    auto& view = *static_cast<Track::View*>(f.a.view);
    JSONReader r;
    copyClips(r, {&f.clip(5000, 321)}, ms(5000));
    QMimeData mime;
    mime.setData(clipsMimeType, r.toByteArray());
    const auto send = [&](QEvent::Type t, QPointF at) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos(at);
      ev.setScenePos(view.mapToScene(at));
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      f.scene.sendEvent(&view, &ev);
    };
    send(QEvent::GraphicsSceneDragEnter, {300, 50});
    REQUIRE(view.drop());
    // Nothing wrong is said before it is known
    CHECK_FALSE(view.drop()->length);
    // Without any move
    score::test::spin(250);
    REQUIRE(view.drop());
    REQUIRE(view.drop()->length);
    CHECK(*view.drop()->length == ms(321));
    for(const double y : {3., 15., 40., 60., 85., 98.})
    {
      send(QEvent::GraphicsSceneDragMove, {300, y});
      REQUIRE(view.drop());
      CHECK(view.drop()->length == ms(321));
    }
    send(QEvent::GraphicsSceneDragLeave, {300, 50});
    CHECK_FALSE(view.drop());
    score::test::spin(150);
    CHECK_FALSE(view.drop());
    CHECK(c.start() == ms(200));
  });
}

TEST_CASE("The slope of a fade is taken as the segment of an automation", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 400);
    auto& view = *static_cast<Track::View*>(f.a.view);
    {
      EditBuilder edit{f.ctx};
      auto p = c.placement();
      p.settings.setFadeIn(ms(100));
      edit.place(c, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::FadeClips{edit.finish()});
    }
    const auto line = view.fadeLine(c, c.clip().settings());
    REQUIRE(line);
    const auto on = line->at(250.);
    f.hover(on);
    CHECK(view.hit(on).part == Track::Part::FadeInBend);
    CHECK(view.cursor().shape() == score::Skin::instance().CursorScaleV.shape());
    // Beside it, the clip
    CHECK(view.hit(on + QPointF{0., 25.}).part == Track::Part::Body);
    // The edge is still to trim
    CHECK(view.hit(line->at(202.) - QPointF{0., 1.}).part == Track::Part::Start);

    f.step("bent without Shift", [&] { f.drag(on, on + QPointF{0., -15.}); }, [&] {
      CHECK(c.clip().settings().fadeInBend > 0.1);
      CHECK(c.clip().settings().fadeIn == ms(100));
      CHECK(c.start() == ms(200));
    });

    const auto index = f.doc.commandStack().currentIndex();
    f.click(on);
    CHECK(f.doc.commandStack().currentIndex() == index);
    CHECK(c.selection.get());
    CHECK(view.picked().clip == &c);
    CHECK(view.picked().point == FadePoint::InBend);
    f.leave();
    CHECK(view.picked().point == FadePoint::InBend);
    f.click({400, 60});
    CHECK(view.picked().point == FadePoint::None);

    // Delete is about what is lit: the fade, then its clip
    {
      EditBuilder edit{f.ctx};
      auto p = c.placement();
      p.settings.setFadeOut(ms(100));
      p.settings.fadeInBend = p.settings.fadeOutBend = 0.5;
      edit.place(c, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::FadeClips{edit.finish()});
    }
    const auto id = c.id();
    const auto faded = c.clip().settings();
    for(const bool in : {true, false})
    {
      CAPTURE(in);
      const auto bent = view.fadeLine(c, faded)->at(in ? 250. : 550.);
      f.step("the fade", [&] {
        f.click(bent);
        CHECK(view.picked().point == (in ? FadePoint::InBend : FadePoint::OutBend));
        CHECK(f.a.presenter->remove());
      }, [&] {
        const auto& s = c.clip().settings();
        CHECK(s.fadeIn == (in ? ms(0) : ms(100)));
        CHECK(s.fadeInBend == (in ? 0. : 0.5));
        CHECK(s.fadeOut == (in ? ms(100) : ms(0)));
        CHECK(s.fadeOutBend == (in ? 0.5 : 0.));
        CHECK(c.selection.get());
        CHECK(view.picked().point == FadePoint::None);
      });
      CHECK(c.clip().settings() == faded);
    }
    CHECK(c.selection.get());
    CHECK(f.a.presenter->remove());
    CHECK(f.track.clips.find(id) == f.track.clips.end());
    f.doc.commandStack().undo();
    f.doc.commandStack().undo();
    f.click(on);
    CHECK(view.picked().point == FadePoint::InBend);
    f.ctx.selectionStack.deselect();
    CHECK(view.picked().point == FadePoint::None);
  });
}

TEST_CASE("Clips are cut on the grid, or anywhere with Shift", "[clips][gui][split]")
{
  inFixture([](Fixture& f) {
    auto& settings = f.ctx.app.settings<Scenario::Settings::Model>();
    settings.setMeasureBars(true);
    settings.setMagneticMeasures(true);
    // The second quarter is at 500 ms: further than what is near on screen
    auto& c = f.clip(100, 900);
    f.click({540, 50});
    f.step("on the grid", [&] { f.key(Qt::Key_S); }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      CHECK(c.end() == ms(500));
    });
    f.step("anywhere", [&] {
      f.hold(Qt::Key_Shift, true);
      f.key(Qt::Key_S, Qt::ShiftModifier);
      f.hold(Qt::Key_Shift, false);
    }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      CHECK(near(c.end(), 540));
    });
  });
}

TEST_CASE("The Split tool shows where a click cuts", "[clips][gui][split][tools]")
{
  inFixture([](Fixture& f) {
    auto& settings = f.ctx.app.settings<Scenario::Settings::Model>();
    settings.setMeasureBars(true);
    settings.setMagneticMeasures(true);
    auto& focus = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
                      f.doc)
                      ->focusManager();
    auto& c = f.clip(100, 900);
    auto& d = f.clip(f.other, 100, 900);
    f.click({540, 50});
    focus.focus(QPointer<Process::LayerPresenter>{f.a.presenter});

    const auto line = score::Skin::instance().Light.main.pen_cosmetic.color().rgb();
    const auto marks = [&](double top) {
      QApplication::processEvents();
      QImage img{2000, 100, QImage::Format_RGB32};
      img.fill(Qt::black);
      {
        QPainter p{&img};
        f.scene.render(&p, QRectF{0., 0., 2000., 100.}, QRectF{0., top, 2000., 100.});
      }
      std::vector<int> res;
      for(int x = 0; x < img.width(); x++)
      {
        int count = 0;
        for(int y = 0; y < 99; y++)
          count += img.pixel(x, y) == line;
        if(count == 99)
          res.push_back(x);
      }
      return res;
    };
    using Marks = std::vector<int>;

    f.hover({540, 50});
    CHECK(marks(0.) == Marks{});

    auto& actions = f.ctx.app.actions;
    actions.action<Actions::SplitTool>().action()->trigger();
    CHECK(marks(0.) == Marks{500});
    f.hover({900, 50});
    CHECK(marks(0.) == Marks{});
    f.hover({540, 50});
    CHECK(marks(0.) == Marks{500});

    // What a click does there
    f.step("a click cuts there", [&] { f.click({540, 50}); }, [&] {
      CHECK(c.end() == ms(500));
      CHECK(marks(0.) == Marks{});
    });

    f.hover({540, 50});
    auto& edition = f.ctx.app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                        .editionSettings();
    f.hold(Qt::Key_Shift, true);
    edition.setLockMode(LockMode::Constrained);
    CHECK(marks(0.) == Marks{540});
    f.hold(Qt::Key_Shift, false);
    edition.setLockMode(LockMode::Free);
    CHECK(marks(0.) == Marks{500});

    f.leave();
    CHECK(marks(0.) == Marks{});

    // All that is selected is cut, and nothing else
    f.hover({540, 50});
    CHECK(marks(100.) == Marks{});
    score::SelectionDispatcher{f.ctx.selectionStack}.select(Selection{&c, &d});
    f.hover({541, 50});
    CHECK(marks(0.) == Marks{500});
    CHECK(marks(100.) == Marks{500});
    score::SelectionDispatcher{f.ctx.selectionStack}.select(Selection{&d});
    f.hover({540, 50});
    CHECK(marks(0.) == Marks{500});
    CHECK(marks(100.) == Marks{});

    actions.action<Actions::SelectTool>().action()->trigger();
    CHECK(marks(0.) == Marks{});
  });
}

TEST_CASE("The mouse says that it is on a fade", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 600);
    auto p = c.placement();
    p.settings.setFadeIn(ms(100));
    p.settings.setFadeOut(ms(100));
    c.setPlacement(p);
    const auto shape = [&](QPointF pos) {
      f.hover(pos);
      return f.on->cursor().pixmap().toImage();
    };
    const auto in = shape({300, 17}), out = shape({700, 17});
    const auto trim = shape({201, 50}), body = shape({500, 50});
    CHECK(!in.isNull());
    CHECK(in != trim);
    CHECK(in != body);
    // That of the points of an automation
    CHECK(out == in);
    CHECK(in == score::Skin::instance().cursor(Qt::CrossCursor).pixmap().toImage());
  });
}

//! Without the scenario of a new document
static Scenario::IntervalModel& emptied(Scenario::IntervalModel& interval)
{
  CommandDispatcher<>{score::IDocument::documentContext(interval).commandStack}.submit(
      new Scenario::Command::RemoveProcessFromInterval{
          interval, interval.processes.begin()->id()});
  return interval;
}

TEST_CASE("Tracks and their clips have colors", "[clips][gui][color]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    const auto& ctx = doc->context();
    auto& interval = emptied(score::test::base_interval(*doc));
    using Recolor = Scenario::Command::ChangeElementColor<Scenario::IntervalModel>;
    const auto recolor = [&](score::Brush score::Skin::*color) {
      CommandDispatcher<>{ctx.commandStack}.submit(new Recolor{interval, color});
    };
    const auto create = [&]() -> Track::Model& {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
      auto& track = m.createProcessInNewSlot<Track::Model>(interval, {});
      m.commit();
      return track;
    };
    const auto color = [](const Track::Model& t) { return t.metadata().getColor(); };
    const score::ColorRef red{&score::Skin::Emphasis3}, green{&score::Skin::Warn1};

    // The first one is drawn as an interval without a color
    create();
    for(int i = 0; i < 5; i++)
      CHECK(color(create()) != score::ColorRef{&score::Skin::Base1});
    for(int i = 0; i < 6; i++)
      doc->commandStack().undo();

    recolor(&score::Skin::Emphasis3);

    auto& first = create();
    CHECK(color(first) == red);
    std::vector<Track::Model*> tracks{&first};
    for(int i = 0; i < 5; i++)
      tracks.push_back(&create());
    const auto scenes = Process::sceneColors();
    for(std::size_t i = 1; i < tracks.size(); i++)
    {
      CHECK(ossia::contains(scenes, color(*tracks[i])));
      for(std::size_t j = 0; j < i; j++)
        CHECK(color(*tracks[i]) != color(*tracks[j]));
    }

    // The same one once redone
    const auto last = color(*tracks.back());
    doc->commandStack().undo();
    CHECK(interval.processes.size() == 5);
    doc->commandStack().redo();
    REQUIRE(interval.processes.size() == 6);
    CHECK(interval.processes.at(Id<Process::ProcessModel>{6}).metadata().getColor() == last);

    // Another color of the interval is for all of them, in one step
    std::vector<score::ColorRef> before;
    for(auto& p : interval.processes)
      before.push_back(p.metadata().getColor());
    const auto index = doc->commandStack().currentIndex();
    recolor(&score::Skin::Warn1);
    CHECK(doc->commandStack().currentIndex() == index + 1);
    const auto all = [&](const score::ColorRef& c) {
      return ossia::all_of(interval.processes, [&](const Process::ProcessModel& p) {
        return p.metadata().getColor() == c;
      });
    };
    CHECK(all(green));
    doc->commandStack().undo();
    std::vector<score::ColorRef> after;
    for(auto& p : interval.processes)
      after.push_back(p.metadata().getColor());
    CHECK(after == before);
    doc->commandStack().redo();
    CHECK(all(green));
    // Those made after have their own again
    const auto next = color(create());
    CHECK(next != green);
    doc->commandStack().undo();
    doc->commandStack().undo();

    // A clip is drawn as its track, unless it has its own
    const auto drawn = [&](Track::Model& track) {
      EditBuilder edit{ctx};
      const auto id = edit.create(track, ms(100), ms(900));
      CommandDispatcher<>{ctx.commandStack}.submit(new Command::AddClips{edit.finish()});
      const auto& pctx
          = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc)
                ->context();
      QGraphicsScene scene;
      QGraphicsRectItem root;
      scene.addItem(&root);
      const auto pixel = [&] {
        TrackLayer layer{track, pctx, &root, 0.};
        QImage img{1000, 100, QImage::Format_RGB32};
        img.fill(Qt::black);
        {
          QPainter p{&img};
          scene.render(&p, QRectF{0., 0., 1000., 100.}, QRectF{0., 0., 1000., 100.});
        }
        return img.pixelColor(500, 6);
      };
      const auto as_track = pixel();
      auto& meta = track.clips.at(id).metadata();
      const auto none = meta.getColor();
      meta.setColor(color(track));
      const auto same = pixel();
      // Warn1 shares its RGB with a scene color in some skins.
      const score::ColorRef distinct{&score::Skin::Warn3};
      CHECK(color(track).getBrush().color().rgba() != distinct.getBrush().color().rgba());
      meta.setColor(distinct);
      const auto own = pixel();
      meta.setColor(none);
      scene.removeItem(&root);
      CHECK(as_track == same);
      CHECK(as_track != own);
    };
    drawn(first);
    drawn(*tracks[1]);
  });
}

TEST_CASE("The object tree shows what is in the selected clips", "[clips][gui][objects]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(100, 900);
    auto& d = f.clip(f.other, 100, 900);
    const auto add = [&] {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
      auto& track = m.createProcessInNewSlot<Track::Model>(c.content(), {});
      m.commit();
      return &track;
    };
    const auto process = add();
    Scenario::ObjectItemModel model{f.ctx, nullptr};
    model.setSelected({&c});
    REQUIRE(model.rowCount({}) == 1);
    const auto root = model.index(0, 0, {});
    CHECK(root.internalPointer() == &c.content());
    CHECK(root.data().toString() == c.metadata().getName());
    REQUIRE(model.rowCount(root) == 1);
    CHECK(model.index(0, 0, root).internalPointer() == process);
    add();
    CHECK(model.rowCount(model.index(0, 0, {})) == 2);

    model.setSelected({&c, &d});
    CHECK(model.rowCount({}) == 2);
    model.setSelected({&d});
    REQUIRE(model.rowCount({}) == 1);
    CHECK(model.rowCount(model.index(0, 0, {})) == 0);

    // Its process alone: as in any interval
    model.setSelected({process});
    REQUIRE(model.rowCount({}) == 1);
    CHECK(model.index(0, 0, {}).internalPointer() == &c.content());
  });
}

TEST_CASE("Files dropped on an interval become what is chosen", "[clips][gui][drop][settings]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    QTemporaryDir dir;
    const auto sound = dir.filePath("hit.wav"), notes = dir.filePath("notes.mid"),
               picture = dir.filePath("picture.png");
    score::test::write_ramp_wav(sound, 48000, 48000);
    {
      libremidi::writer writer;
      writer.ticksPerQuarterNote = 480;
      for(int q = 0; q < 4; q++)
      {
        writer.add_event(0, 0, libremidi::channel_events::note_on(1, 60, 100));
        writer.add_event(480, 0, libremidi::channel_events::note_off(1, 60, 0));
      }
      std::ostringstream out;
      writer.write(out);
      score::test::write_file(notes, QByteArray::fromStdString(out.str()));
      QImage{16, 16, QImage::Format_RGB32}.save(picture);
    }

    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    const auto& ctx = doc->context();
    auto& interval = emptied(score::test::base_interval(*doc));
    auto& stack = doc->commandStack();
    auto& settings = app.settings<Clips::Settings::Model>();
    const Clips::Settings::DroppedFilesChoices choices;
    CHECK(settings.getDroppedFiles() == choices.ask);

    const auto drop = [&](const QString& file, TimeVal at = TimeVal::zero()) {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(file)});
      return app.interfaces<Scenario::IntervalDropHandlerList>().drop(
          ctx, interval, {}, mime, at);
    };
    const auto tracks = [&] {
      std::vector<Track::Model*> res;
      for(auto& p : interval.processes)
        if(auto t = qobject_cast<Track::Model*>(&p))
          res.push_back(t);
      return res;
    };
    score::test::MenuDriver menus;
    const auto choose = [&](const QString& what) {
      menus.answer = [=](QMenu& m) { score::test::click(m, what); };
    };

    // As ever where there is no track
    settings.setDroppedFiles(choices.askWithTracks);
    const auto file = GENERATE(false, true) ? notes : sound;
    REQUIRE(drop(file));
    CHECK(menus.shown == 0);
    CHECK(tracks().empty());
    CHECK(interval.processes.size() == 1);
    stack.undo();

    settings.setDroppedFiles(choices.ask);
    choose("New track");
    REQUIRE(drop(file));
    CHECK(menus.shown == 1);
    REQUIRE(tracks().size() == 1);
    {
      auto& track = *tracks().front();
      REQUIRE(track.clips.size() == 1);
      auto& clip = *track.clips.begin();
      CHECK(clip.start() == TimeVal::zero());
      CHECK(clip.selection.get());
      REQUIRE(score::test::played_by(clip.content()).size() == 1);
      // As for a process
      CHECK(interval.duration.defaultDuration() == clip.clip().settings().length);
    }
    const auto once = stack.currentIndex();

    settings.setDroppedFiles(choices.askWithTracks);
    choose("Process");
    REQUIRE(drop(file));
    CHECK(menus.shown == 2);
    CHECK(interval.processes.size() == 2);
    CHECK(tracks().front()->clips.size() == 1);
    CHECK(stack.currentIndex() == once + 1);
    stack.undo();

    menus.answer = [](QMenu& m) { score::test::press_escape(m); };
    REQUIRE(drop(file));
    CHECK(menus.shown == 3);
    CHECK(stack.currentIndex() == once);

    // A clip of a track is made by a drop on the track
    menus.answer = [](QMenu& m) {
      for(const auto a : m.actions())
        CHECK_FALSE(a->text().contains("Clip in"));
      score::test::press_escape(m);
    };
    REQUIRE(drop(file));
    CHECK(menus.shown == 4);
    CHECK(stack.currentIndex() == once);

    // Where it fell
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    m.resizeInterval(interval, ms(60000));
    m.commit();
    choose("New track");
    REQUIRE(drop(file, ms(7000)));
    CHECK(menus.shown == 5);
    REQUIRE(tracks().size() == 2);
    REQUIRE(tracks().back()->clips.size() == 1);
    CHECK(tracks().back()->clips.begin()->start() == ms(7000));
    CHECK(interval.duration.defaultDuration() == ms(60000));
    stack.undo();

    // Nothing is asked for what has no course
    REQUIRE(drop(picture));
    CHECK(menus.shown == 5);
    stack.undo();

    settings.setDroppedFiles(choices.track);
    REQUIRE(drop(file));
    CHECK(tracks().size() == 2);
    settings.setDroppedFiles(choices.clip);
    REQUIRE(drop(file));
    CHECK(tracks().size() == 2);
    CHECK(tracks().back()->clips.size() == 2);
    settings.setDroppedFiles(choices.process);
    REQUIRE(drop(file));
    CHECK(tracks().size() == 2);
    CHECK(interval.processes.size() == 3);
    CHECK(menus.shown == 5);
    settings.setDroppedFiles(choices.ask);
  });
}

TEST_CASE("Files dropped in a scenario become what is chosen, and it can be remembered", "[clips][gui][drop][settings]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    QTemporaryDir dir;
    const auto sound = dir.filePath("hit.wav");
    score::test::write_ramp_wav(sound, 48000, 48000);
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QApplication::processEvents();
    auto& scenario = score::test::base_scenario(*doc);
    score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc)
        ->focusFrontProcess();
    const auto pres = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                          .focusedPresenter();
    REQUIRE(pres);
    auto& stack = doc->commandStack();
    auto& settings = app.settings<Clips::Settings::Model>();
    const Clips::Settings::DroppedFilesChoices choices;
    REQUIRE(settings.getDroppedFiles() == choices.ask);

    const int steps = stack.currentIndex();
    const auto drop = [&] {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(sound)});
      return app.interfaces<Scenario::DropHandlerList>().drop(*pres, {300., 200.}, mime);
    };
    const auto box = [&]() -> Scenario::IntervalModel& {
      REQUIRE(scenario.intervals.size() == 1);
      return *scenario.intervals.begin();
    };
    score::test::MenuDriver menus;
    const auto choose = [&](const QString& what) {
      menus.answer = [=](QMenu& m) { score::test::click(m, what); };
    };

    menus.answer = [](QMenu& m) { score::test::press_escape(m); };
    REQUIRE(drop());
    CHECK(menus.shown == 1);
    CHECK(menus.items == QStringList{"Process", "New track", "Remember my choice"});
    CHECK(stack.currentIndex() == steps);
    CHECK(scenario.intervals.size() == 0);

    choose("New track");
    REQUIRE(drop());
    CHECK(menus.shown == 2);
    CHECK(stack.currentIndex() == steps + 1);
    {
      auto& itv = box();
      REQUIRE(itv.processes.size() == 1);
      const auto track = qobject_cast<Track::Model*>(&*itv.processes.begin());
      REQUIRE(track);
      REQUIRE(track->clips.size() == 1);
      const auto& clip = *track->clips.begin();
      CHECK(clip.start() == TimeVal::zero());
      CHECK(clip.selection.get());
      CHECK(itv.duration.defaultDuration() == clip.clip().settings().length);
    }
    stack.undo();
    CHECK(scenario.intervals.size() == 0);
    stack.redo();
    CHECK(box().processes.size() == 1);
    stack.undo();

    choose("Process");
    REQUIRE(drop());
    CHECK(!qobject_cast<Track::Model*>(&*box().processes.begin()));
    CHECK(settings.getDroppedFiles() == choices.ask);
    stack.undo();

    // Kept with a choice only
    const auto check = [](QMenu& m) {
      const auto box = m.findChild<QCheckBox*>();
      CHECK(box);
      if(box)
        box->click();
      CHECK(m.isVisible());
    };
    menus.answer = [&](QMenu& m) {
      check(m);
      score::test::press_escape(m);
    };
    REQUIRE(drop());
    CHECK(settings.getDroppedFiles() == choices.ask);
    for(const auto& [what, setting] :
        {std::pair{"New track", choices.track}, std::pair{"Process", choices.process}})
    {
      settings.setDroppedFiles(choices.ask);
      menus.answer = [&, what = what](QMenu& m) {
        check(m);
        score::test::click(m, what);
      };
      const int shown = menus.shown;
      REQUIRE(drop());
      CHECK(menus.shown == shown + 1);
      CHECK(settings.getDroppedFiles() == setting);
      stack.undo();
      REQUIRE(drop());
      CHECK(menus.shown == shown + 1);
      CHECK(
          bool(qobject_cast<Track::Model*>(&*box().processes.begin()))
          == (setting == choices.track));
      stack.undo();
    }
    settings.setDroppedFiles(choices.ask);
  });
}

TEST_CASE("Each track of a MIDI file can have its own", "[clips][gui][drop][midi]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    QTemporaryDir dir;
    const auto write = [&](const char* name, std::vector<int> pitches) {
      libremidi::writer writer;
      writer.ticksPerQuarterNote = 480;
      // The first one has the name of the song and no note
      const auto title = [&](int track, const std::string& text) {
        libremidi::message msg;
        msg.bytes = {0xFF, 0x03, uint8_t(text.size())};
        msg.bytes.insert(msg.bytes.end(), text.begin(), text.end());
        writer.add_event(0, track, msg);
      };
      title(0, "Song");
      for(std::size_t t = 0; t < pitches.size(); t++)
      {
        const int track = int(t) + 1;
        title(track, "Part " + std::to_string(track));
        for(int q = 0; q < 4; q++)
        {
          writer.add_event(0, track, libremidi::channel_events::note_on(1, pitches[t], 100));
          writer.add_event(480, track, libremidi::channel_events::note_off(1, pitches[t], 0));
        }
      }
      std::ostringstream out;
      writer.write(out);
      const auto path = dir.filePath(name);
      score::test::write_file(path, QByteArray::fromStdString(out.str()));
      return QUrl::fromLocalFile(path);
    };
    const auto three = write("three.mid", {40, 50, 60}), one = write("one.mid", {70});

    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    const auto& ctx = doc->context();
    auto& interval = emptied(score::test::base_interval(*doc));
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    m.resizeInterval(interval, ms(60000));
    m.commit();
    auto& stack = doc->commandStack();
    auto& settings = app.settings<Clips::Settings::Model>();
    const Clips::Settings::DroppedFilesChoices choices;
    settings.setDroppedFiles(choices.ask);
    // The interval is not empty: it keeps its length
    score::test::add_process(*doc, "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2", {});

    score::test::MenuDriver menus;
    bool offered = false;
    const auto drop = [&](QList<QUrl> urls, const QString& what) {
      offered = false;
      menus.answer = [&, what](QMenu& m) {
        for(const auto a : m.actions())
          offered |= a->text() == "New track per MIDI track";
        score::test::click(m, what);
      };
      QMimeData mime;
      mime.setUrls(urls);
      REQUIRE(app.interfaces<Scenario::IntervalDropHandlerList>().drop(
          ctx, interval, {}, mime, ms(1000)));
    };
    const auto tracks = [&] {
      std::vector<Track::Model*> res;
      for(auto& p : interval.processes)
        if(auto t = qobject_cast<Track::Model*>(&p); t && !t->clips.empty())
          res.push_back(t);
      return res;
    };
    const auto pitchOf = [](const TrackClip& c) {
      REQUIRE(score::test::played_by(c.content()).size() == 1);
      const auto& notes
          = safe_cast<Midi::ProcessModel&>(*score::test::played_by(c.content()).front()).notes;
      REQUIRE(notes.size() == 4);
      return int(notes.begin()->pitch());
    };

    // With a single track there is nothing to choose
    drop({one}, "New track");
    CHECK_FALSE(offered);
    stack.undo();

    const auto index = stack.currentIndex();
    drop({three}, "New track per MIDI track");
    CHECK(offered);
    CHECK(stack.currentIndex() == index + 1);
    const auto made = tracks();
    REQUIRE(made.size() == 3);
    for(int i = 0; i < 3; i++)
    {
      REQUIRE(made[i]->clips.size() == 1);
      auto& clip = *made[i]->clips.begin();
      CHECK(clip.start() == ms(1000));
      CHECK(pitchOf(clip) == 40 + 10 * i);
      CHECK(clip.metadata().getName() == QStringLiteral("Part %1").arg(i + 1));
      CHECK(made[i]->metadata().getName() == QStringLiteral("Part %1").arg(i + 1));
    }
    stack.undo();
    CHECK(tracks().empty());
    stack.redo();
    CHECK(tracks().size() == 3);
    stack.undo();

    // One clip with everything
    drop({three}, "New track");
    REQUIRE(tracks().size() == 1);
    REQUIRE(tracks().front()->clips.size() == 1);
    CHECK(score::test::played_by(tracks().front()->clips.begin()->content()).size() == 3);
    stack.undo();

    // Two files, one after the other
    drop({three, one}, "New track per MIDI track");
    REQUIRE(tracks().size() == 3);
    const auto clips = tracks().front()->clipsByDate();
    REQUIRE(clips.size() == 2);
    CHECK(clips[1]->start() == clips[0]->end());
    CHECK(pitchOf(*clips[1]) == 70);
    stack.undo();

    // A menu wants the mouse to move before the click: not the same place twice
    drop({three}, "New track");
    stack.undo();

    // In the new box of a scenario too, and as it was chosen for the next ones
    auto other = score::test::new_document(app);
    REQUIRE(other);
    QApplication::processEvents();
    auto& scenario = score::test::base_scenario(*other);
    score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(*other)
        ->focusFrontProcess();
    const auto pres = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                          .focusedPresenter();
    REQUIRE(pres);
    menus.answer = [](QMenu& m) {
      const auto box = m.findChild<QCheckBox*>();
      CHECK(box);
      if(box)
        box->click();
      score::test::click(m, "New track per MIDI track");
    };
    const int asked = menus.shown;
    for(int n = 0; n < 2; n++)
    {
      QMimeData mime;
      mime.setUrls({three});
      REQUIRE(app.interfaces<Scenario::DropHandlerList>().drop(*pres, {300., 200.}, mime));
      CHECK(menus.shown == asked + 1);
      CHECK(settings.getDroppedFiles() == choices.trackForEach);
      REQUIRE(scenario.intervals.size() == 1);
      auto& box = *scenario.intervals.begin();
      REQUIRE(box.processes.size() == 3);
      for(auto& p : box.processes)
      {
        const auto track = qobject_cast<Track::Model*>(&p);
        REQUIRE(track);
        CHECK(track->clips.size() == 1);
      }
      other->commandStack().undo();
      CHECK(scenario.intervals.size() == 0);
    }
    settings.setDroppedFiles(choices.ask);
  });
}

TEST_CASE("The Split tool is for tracks", "[clips][gui][split][tools]")
{
  inFixture([](Fixture& f) {
    auto& actions = f.ctx.app.actions;
    auto split = actions.action<Actions::SplitTool>().action();
    auto select = actions.action<Actions::SelectTool>().action();
    auto& tools = f.ctx.app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                      .editionSettings();
    auto& focus = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
                      f.doc)
                      ->focusManager();
    focus.focusNothing();
    CHECK(!split->isEnabled());

    auto& c = f.clip(100, 900);
    f.click({540, 50});
    focus.focus(QPointer<Process::LayerPresenter>{f.a.presenter});
    CHECK(split->isEnabled());
    CHECK(select->isEnabled());

    split->trigger();
    CHECK(tools.tool() == Scenario::Tool::Split);
    const auto index = f.doc.commandStack().currentIndex();
    f.step("a click cuts", [&] { f.click({540, 50}); }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      CHECK(near(c.end(), 540));
    });
    CHECK(tools.tool() == Scenario::Tool::Split);
    // It neither moves nor opens anything
    f.drag({700, 50}, {800, 50});
    CHECK(c.start() == ms(100));
    CHECK(f.doc.commandStack().currentIndex() == index + 1);
    f.doc.commandStack().undo();

    // From a track to another one
    auto& d = f.clip(f.other, 100, 900);
    f.on = f.b.view;
    f.step("a click cuts there", [&] { f.click({540, 50}); }, [&] {
      CHECK(near(d.end(), 540));
    });
    CHECK(tools.tool() == Scenario::Tool::Split);
    f.on = f.a.view;

    select->trigger();
    f.step("moves again", [&] { f.drag({200, 50}, {800, 50}); }, [&] {
      CHECK(near(c.start(), 700));
      CHECK(f.track.clips.size() == 1);
    });

    split->trigger();
    focus.focusNothing();
    CHECK(tools.tool() == Scenario::Tool::Select);
    CHECK(!split->isEnabled());
  });
}

TEST_CASE("What a file says of its loop is kept by its clip", "[clips][gui][drop][loop]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    // Eight quarters, and a file that says nothing
    const auto loop = dir.filePath("drum loop 120bpm.wav"), hit = dir.filePath("hit.wav");
    score::test::write_ramp_wav(loop, 48000, 192000);
    score::test::write_ramp_wav(hit, 48000, 24000);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(loop), QUrl::fromLocalFile(hit)});
    const auto check = [](const ClipModel& clip, EndMode end) {
      REQUIRE(score::test::played_by(clip.content()).size() == 1);
      CHECK(score::test::played_by(clip.content()).front()->loops() == (end == EndMode::Loop));
      CHECK(clip.settings().end == end);
    };
    f.step("in a track", [&] {
      REQUIRE(Track::drop(f.track, ms(0), mime).size() == 2);
    }, [&] {
      const auto clips = f.track.clipsByDate();
      check(clips[0]->clip(), EndMode::Loop);
      check(clips[1]->clip(), EndMode::Stop);
    });
  });
}

TEST_CASE("A MIDI file fills its last bar in a clip", "[clips][gui][drop][midi]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    const auto drop = [&](const char* name, int numerator, int quarters) {
      libremidi::writer w;
      w.ticksPerQuarterNote = 480;
      if(numerator)
        w.add_event(0, 0, libremidi::meta_events::time_signature(numerator, 4, 24, 8));
      for(int q = 0; q < quarters; q++)
      {
        w.add_event(0, 0, libremidi::channel_events::note_on(1, 60, 100));
        w.add_event(480, 0, libremidi::channel_events::note_off(1, 60, 0));
      }
      std::ostringstream out;
      w.write(out);
      const auto data = std::move(out).str();
      const auto path = dir.filePath(name);
      QFile file{path};
      REQUIRE(file.open(QIODevice::WriteOnly));
      file.write(data.data(), qsizetype(data.size()));
      file.close();
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(path)});
      const auto made = Track::drop(f.track, ms(0), mime);
      REQUIRE(made.size() == 1);
      return made.front();
    };
    const auto length = [](const TrackClip& c) {
      CHECK(c.clip().contentDuration() == c.clip().settings().length);
      return c.clip().contentDuration();
    };
    auto seven = drop("seven.mid", 0, 7);
    CHECK(near(length(*seven), 4000));
    auto& notes
        = safe_cast<Midi::ProcessModel&>(*score::test::played_by(seven->content()).front()).notes;
    REQUIRE(notes.size() == 7);
    for(auto& n : notes)
      if(n.id() == notes.begin()->id())
        CHECK(std::abs(n.duration() * 4000. - 500.) < 5.);
    CHECK(near(length(*drop("eight.mid", 4, 8)), 4000));
    CHECK(near(length(*drop("waltz.mid", 3, 5)), 3000));
  });
}

TEST_CASE("The content of a loop turns round", "[clips][gui][slip][loop]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    f.click({300, 50});
    f.key(Qt::Key_L);
    REQUIRE(c.clip().settings().end == EndMode::Loop);
    const auto slip = [&](double to) {
      QWindowSystemInterface::handleKeyEvent(
          nullptr, QEvent::KeyPress, Qt::Key_Alt, Qt::AltModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
      f.drag({300, 50}, {to, 50});
      QWindowSystemInterface::handleKeyEvent(
          nullptr, QEvent::KeyRelease, Qt::Key_Alt, Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
    };
    const auto start = [&] { return c.clip().settings().contentStart; };
    f.step("right", [&] { slip(350); }, [&] { CHECK(near(start(), 250)); });
    f.step("left", [&] { slip(250); }, [&] { CHECK(near(start(), 50)); });
    f.step("more than a turn", [&] { slip(1000); }, [&] {
      CHECK(near(start(), 200));
    });
  });
}

TEST_CASE("Files dropped on a track become clips", "[clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    const auto one = dir.filePath("one.wav"), two = dir.filePath("two.wav");
    score::test::write_ramp_wav(one, 48000, 24000);
    score::test::write_ramp_wav(two, 48000, 48000);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(one), QUrl::fromLocalFile(two)});
    CHECK(Clips::canDrop(mime, f.pctx));

    f.step("drop", [&] {
      REQUIRE(Track::drop(f.track, ms(100), mime).size() == 2);
    }, [&] {
      const auto clips = f.track.clipsByDate();
      REQUIRE(clips.size() == 2);
      CHECK(clips[0]->start() == ms(100));
      CHECK(clips[1]->start() == clips[0]->end());
      CHECK(std::abs(clips[0]->clip().settings().length.msec() - 500.) < 1.);
      CHECK(score::test::played_by(clips[0]->content()).size() == 1);
      CHECK(f.track.kind() != QString{});
    });
  });
}

TEST_CASE("What is in a clip leaves it with nothing else to set", "[clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    f.step("fill", [&] {
      Scenario::Command::Macro m{new Command::DropInTrack, f.ctx};
      m.createProcessInNewSlot(
          c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {});
      forwardOutlets(m, c.content());
      m.commit();
    }, [&] {
      REQUIRE(score::test::played_by(c.content()).size() == 1);
      for(const Process::Outlet* outlet : score::test::played_by(c.content()).front()->outlets())
      {
        // By a cable to its outputs
        CHECK(Process::isMarkedPropagated(*outlet));
        CHECK_FALSE(outlet->propagate());
      }
    });
  });
}

TEST_CASE("Clips are added, duplicated and renamed in place", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    f.click({350, 50});
    f.step("duplicate", [&] { f.key(Qt::Key_D, Qt::ControlModifier); }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      const auto clips = f.track.clipsByDate();
      CHECK(clips[1]->start() == c.end());
      CHECK(clips[1]->selection.get());
    });

    f.click({350, 50});
    f.step("rename", [&] {
      f.key(Qt::Key_F2);
      f.type(*f.a.view, "Verse");
    }, [&] {
      CHECK(c.metadata().getName() == "Verse");
      CHECK(c.content().metadata().getName() == "Verse");
    });

    f.step("double-click on nothing", [&] { f.doubleClick({1200, 50}); }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      const auto clips = f.track.clipsByDate();
      CHECK(near(clips[1]->start(), 1200));
      CHECK(score::test::played_by(clips[1]->content()).empty());
    });
    f.step("a bar of the measure there", [&] { f.doubleClick({1200, 50}); }, [&] {
      const auto metrics = Scenario::closestParentWithMusicalMetrics(
          &score::test::base_interval(f.doc));
      REQUIRE(metrics.parent);
      const auto sig = metrics.parent->timeSignatureMap().begin()->second;
      CHECK(
          f.track.clipsByDate()[1]->clip().settings().length
          == ms(2000. * sig.upper / sig.lower));
    });
    auto& base = score::test::base_interval(f.doc);
    const auto measures = base.timeSignatureMap();
    auto waltz = measures;
    waltz[TimeVal::zero()] = {3, 4};
    base.setTimeSignatureMap(waltz);
    f.doubleClick({1200, 50});
    CHECK(f.track.clipsByDate()[1]->clip().settings().length == ms(1500));
    f.doc.commandStack().undo();
    base.setTimeSignatureMap(measures);
    // It does not go over the next one
    f.step("double-click before a clip", [&] { f.doubleClick({100, 50}); }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      CHECK(f.track.clipsByDate()[0]->end() == c.start());
    });
  });
}

TEST_CASE("Clips are copied by dragging with Ctrl", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    auto& d = f.clip(600, 100);
    f.click({350, 50});
    const auto ctrl = [](bool held) {
      QWindowSystemInterface::handleKeyEvent(
          nullptr, held ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_Control,
          held ? Qt::ControlModifier : Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
    };
    f.step("on the track", [&] {
      ctrl(true);
      // Its start snaps to the end of the other
      f.drag({350, 50}, {853, 50});
      ctrl(false);
    }, [&] {
      REQUIRE(f.track.clips.size() == 3);
      CHECK(c.start() == ms(200));
      const auto clips = f.track.clipsByDate();
      CHECK(clips[2]->start() == d.end());
      CHECK(clips[2]->clip().settings() == c.clip().settings());
      CHECK(clips[2]->selection.get());
      CHECK(!c.selection.get());
    });
    f.click({350, 50});
    f.step("to another track", [&] {
      ctrl(true);
      f.drag({350, 50}, {350, 150});
      ctrl(false);
    }, [&] {
      CHECK(f.track.clips.size() == 2);
      REQUIRE(f.other.clips.size() == 1);
      CHECK(f.other.clips.begin()->start() == c.start());
    });
    const auto index = f.doc.commandStack().currentIndex();
    ctrl(true);
    f.click({350, 50});
    f.mouse(QEvent::GraphicsSceneMousePress, {350, 50}, {350, 50});
    f.mouse(QEvent::GraphicsSceneMouseMove, {850, 50}, {350, 50});
    f.key(Qt::Key_Escape);
    f.mouse(QEvent::GraphicsSceneMouseRelease, {850, 50}, {350, 50});
    ctrl(false);
    CHECK(f.doc.commandStack().currentIndex() == index);
  });
}

TEST_CASE("The menu of a track waits for the focus asked by the click", "[clips][gui][menus]")
{
  inFixture([](Fixture& f) {
    int asked = 0;
    QObject::connect(
        f.on, &Process::LayerView::askContextMenu, f.on, [&] { asked++; });
    QGraphicsSceneContextMenuEvent ev{QEvent::GraphicsSceneContextMenu};
    ev.setPos({300, 50});
    ev.setScenePos({300, 50});
    f.scene.sendEvent(f.on, &ev);
    CHECK(asked == 0);
    QApplication::processEvents();
    CHECK(asked == 1);
  });
}

TEST_CASE("The inspector of a clip fits in the narrowest panel", "[clips][gui][inspector]")
{
  inFixture([](Fixture& f) {
    const auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&f.clip(200, 300)}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> w{widgets[0]};
    const auto area = w->findChild<QScrollArea*>();
    REQUIRE(area);
    REQUIRE(area->widget());
    // As InspectorPanelDelegate
    CHECK(area->widget()->minimumSizeHint().width() <= 200);
  });
}

TEST_CASE("A clip has one inspector, from wherever it is reached", "[clips][gui][inspector]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    const auto make = [&](const IdentifiedObjectAbstract& o) {
      auto ws = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
          f.ctx, {&o}, nullptr);
      REQUIRE(ws.size() == 1);
      std::unique_ptr<QWidget> w{ws[0]};
      w->resize(260, 900);
      w->show();
      score::test::spin(50);
      return w;
    };
    const auto rows = [](QWidget& w) {
      QStringList res;
      for(auto section : w.findChildren<score::CollapsibleSection*>())
        if(section->isVisible())
          res += "[" + section->header()->text() + "]";
      for(auto label : w.findChildren<Inspector::RowLabel*>())
        if(label->isVisible())
        {
          INFO(label->text().toStdString());
          CHECK_FALSE(label->isElided());
          res += label->text();
        }
      for(auto b : w.findChild<Inspector::Header*>()->findChildren<QToolButton*>())
        res += b->toolTip();
      return res;
    };
    const auto clip = make(c), interval = make(c.content());
    CHECK(rows(*clip) == rows(*interval));
    // Those of the clip, and those of its interval
    for(auto name : {"Start", "Length", "Content start", "At the end", "Speed", "Layer",
                     "Full length", "Fade in", "Fade out", "Audio Out", "[Trigger]",
                     "[Condition]", "[Output]", "[Scenes]"})
    {
      INFO(name);
      CHECK(rows(*clip).contains(name));
    }
    CHECK(interval->findChild<QToolButton*>("Muted"));

    // The speeds have their room, down to the narrowest panel
    for(int width : {200, 230, 260, 400})
    {
      clip->resize(width, 900);
      score::test::spin(30);
      const auto speeds
          = clip->findChild<QWidget*>("SpeedSlider")->findChildren<Inspector::ChoiceButton*>();
      REQUIRE(speeds.size() == 5);
      for(auto b : speeds)
      {
        INFO(width << ": " << b->accessibleName().toStdString() << ", " << b->width());
        const auto number = b->accessibleName().section(' ', -1);
        CHECK(b->fontMetrics().horizontalAdvance(number) + 4 <= b->width());
      }
    }

    // In the full view, from its background too
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    CHECK(rows(*make(c)) == rows(*clip));
    CHECK(rows(*make(c.content())) == rows(*clip));
    pres.setDisplayedInterval(qobject_cast<Scenario::IntervalModel*>(f.track.parent()));

    // One writes, the other follows
    f.step("start", [&] {
      auto box = interval->findChildren<score::TimeSpinBox*>().front();
      box->setTime(ms(350));
      box->editingFinished();
    }, [&] { CHECK(c.start() == ms(350)); });
    f.step("condition", [&] {
      clip->findChild<QWidget*>("ConditionSection")
          ->findChild<QCheckBox*>("ExpressionEnabled")
          ->click();
    }, [&] { CHECK(c.clip().startEvent().active()); });
    f.step("trigger", [&] {
      clip->findChild<QWidget*>("TriggerSection")
          ->findChild<QCheckBox*>("TriggerEnabled")
          ->click();
    }, [&] { CHECK(c.clip().startTimeSync().active()); });

    // The same from the header, which the sections and the other inspector follow
    for(int width : {200, 230, 400})
    {
      clip->resize(width, 900);
      score::test::spin(30);
      const auto header = clip->findChild<Inspector::Header*>();
      for(auto b : header->findChildren<QToolButton*>())
      {
        INFO(width << ": " << b->toolTip().toStdString());
        CHECK(b->mapTo(header, b->rect().bottomRight()).x() < header->width());
      }
    }
    const auto toggle = [&](const char* button, const char* section, const char* box,
                            auto active) {
      INFO(button);
      auto b = clip->findChild<Inspector::Header*>()->findChild<QToolButton*>(button);
      REQUIRE(b);
      const auto shown = [&](bool on) {
        score::test::spin(30);
        CHECK(active() == on);
        for(auto w : {clip.get(), interval.get()})
        {
          CHECK(w->findChild<QToolButton*>(button)->isChecked() == on);
          CHECK(
              w->findChild<QWidget*>(section)->findChild<QCheckBox*>(box)->isChecked()
              == on);
        }
      };
      const auto steps = f.doc.commandStack().currentIndex();
      const bool before = active();
      shown(before);
      b->click();
      shown(!before);
      CHECK(f.doc.commandStack().currentIndex() == steps + 1);
      b->click();
      shown(before);
      CHECK(f.doc.commandStack().currentIndex() == steps + 2);
      f.doc.commandStack().undo();
      shown(!before);
      f.doc.commandStack().undo();
      shown(before);
    };
    toggle("ConditionButton", "ConditionSection", "ExpressionEnabled", [&] {
      return c.clip().startEvent().active();
    });
    toggle("TriggerButton", "TriggerSection", "TriggerEnabled", [&] {
      return c.clip().startTimeSync().active();
    });

    // With both, nothing is cut in the narrowest panel
    const auto steps = f.doc.commandStack().currentIndex();
    for(auto name : {"ConditionButton", "TriggerButton"})
      if(auto b = clip->findChild<QToolButton*>(name); !b->isChecked())
        b->click();
    clip->resize(200, 900);
    score::test::spin(50);
    REQUIRE(clip->width() == 200);
    int areas = 0;
    for(auto area : clip->findChildren<QScrollArea*>())
      if(area->isVisible() && area->widget())
      {
        areas++;
        CHECK(area->widget()->width() <= area->viewport()->width());
      }
    CHECK(areas > 0);
    while(f.doc.commandStack().currentIndex() > steps)
      f.doc.commandStack().undo();
  });
}

TEST_CASE("Delete is about what was clicked in a track", "[clips][gui][keys]")
{
  inFixture([](Fixture& f) {
    f.clip(200, 300);
    auto& stack = f.ctx.selectionStack;
    score::SelectionDispatcher{stack}.select(f.other);
    f.click({900, 50});
    CHECK(stack.currentSelection().size() == 1);
    CHECK(f.track.selection.get());
    const auto index = f.doc.commandStack().currentIndex();
    CHECK(f.a.presenter->remove());
    CHECK(f.a.presenter->cut());
    CHECK(f.doc.commandStack().currentIndex() == index);

    // As a click on the title of the process does
    f.b.view->setFocus();
    CHECK_FALSE(f.a.presenter->remove());

    f.click({300, 50});
    f.step("a clip", [&] { CHECK(f.a.presenter->remove()); }, [&] {
      CHECK(f.track.clips.empty());
    });
  });
}

TEST_CASE("Several clips are changed at once in the inspector", "[clips][gui][inspector]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(200, 300);
    auto& b = f.clip(f.other, 700, 200);
    const auto widgets = f.ctx.app.interfaces<Inspector::InspectorWidgetList>().make(
        f.ctx, {&a, &b}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> w{widgets[0]};
    const auto field = [&]<typename T>(const char* name, T*) {
      T* res{};
      for(auto label : w->findChildren<QLabel*>())
        if(label->text() == QLatin1String(name))
          res = qobject_cast<T*>(label->buddy());
      REQUIRE(res);
      CHECK(!res->toolTip().isEmpty());
      return res;
    };
    const auto time = [&](const char* name, double t) {
      auto box = field(name, (score::TimeSpinBox*)nullptr);
      if(t >= 0.)
      {
        box->setPlaceholder({});
        box->setTime(ms(t));
      }
      box->editingFinished();
    };

    const auto index = f.doc.commandStack().currentIndex();
    for(auto name : {"Start", "Length", "Content start", "Fade in", "Fade out"})
      time(name, -1.);
    CHECK(f.doc.commandStack().currentIndex() == index);

    f.step("they move together", [&] { time("Start", 250.); }, [&] {
      CHECK(a.start() == ms(250));
      CHECK(b.start() == ms(750));
    });
    f.step("length", [&] { time("Length", 100.); }, [&] {
      CHECK(a.clip().settings().length == ms(100));
      CHECK(b.clip().settings().length == ms(100));
    });
    f.step("gain", [&] {
      auto box = field("Volume", (QDoubleSpinBox*)nullptr);
      for(double db : {-1., -3., -6.})
        box->setValue(db);
      box->editingFinished();
    }, [&] {
      CHECK(std::abs(a.clip().settings().gain - std::pow(10., -6. / 20.)) < 1e-6);
      CHECK(b.clip().settings().gain == a.clip().settings().gain);
    });
    f.step("mute", [&] { w->findChild<QToolButton*>("Muted")->click(); }, [&] {
      CHECK(a.muted());
      CHECK(b.muted());
    });

    const auto loopStart = field("Loop start", (score::TimeSpinBox*)nullptr);
    CHECK(!loopStart->isVisibleTo(w.get()));
    const auto end = field("At the end", (QComboBox*)nullptr);
    f.step("loop", [&] { end->setCurrentIndex(int(EndMode::Loop)); }, [&] {
      CHECK(a.clip().settings().end == EndMode::Loop);
      CHECK(b.clip().settings().end == EndMode::Loop);
    });
    // It shows what was undone a little later
    score::test::spin(50);
    CHECK(!loopStart->isVisibleTo(w.get()));
    end->setCurrentIndex(int(EndMode::Loop));
    CHECK(loopStart->isVisibleTo(w.get()));
    f.step("loop length", [&] { time("Loop length", 50.); }, [&] {
      CHECK(a.clip().loop() == ContentLoop{ms(0), ms(50)});
      CHECK(b.clip().loop() == ContentLoop{ms(0), ms(50)});
    });
    f.step("loop start", [&] { time("Loop start", 30.); }, [&] {
      CHECK(a.clip().loop() == ContentLoop{ms(30), a.clip().contentDuration()});
      CHECK(b.clip().loop() == ContentLoop{ms(30), b.clip().contentDuration()});
    });
  });
}

TEST_CASE("Clips of several tracks are edited together", "[clips][gui][tracks]")
{
  inFixture([](Fixture& f) {
    auto& third = f.addTrack(f.doc);
    TrackLayer layer{third, f.pctx, &f.root, 200.};
    auto& a = f.clip(200, 300);
    auto& b = f.clip(f.other, 400, 100);
    const auto onOther = [&](auto&& gesture) {
      f.on = f.b.view;
      gesture();
      f.on = f.a.view;
    };
    const auto selectBoth = [&](Qt::Key with) {
      f.click({300, 50});
      f.hold(with, true);
      onOther([&] { f.click({450, 50}); });
      f.hold(with, false);
      // Undoing makes them again
      CHECK(f.track.clips.begin()->selection.get());
      CHECK(f.other.clips.begin()->selection.get());
    };

    SECTION("chosen one by one")
    {
      const auto with = GENERATE(Qt::Key_Shift, Qt::Key_Control);
      selectBoth(with);
      f.hold(with, true);
      onOther([&] { f.click({450, 50}); });
      f.hold(with, false);
      CHECK(a.selection.get());
      CHECK(!b.selection.get());
    }
    SECTION("chosen alone, in another track or nowhere")
    {
      const auto pushed = [&] { return f.ctx.selectionStack.currentSelection().size(); };
      f.click({300, 50});
      onOther([&] { f.click({450, 50}); });
      CHECK(!a.selection.get());
      CHECK(b.selection.get());
      CHECK(pushed() == 1);
      f.click({1000, 50});
      CHECK(!a.selection.get());
      CHECK(!b.selection.get());
      CHECK(f.track.selection.get());
      CHECK(pushed() == 1);
      selectBoth(Qt::Key_Shift);
      onOther([&] { f.click({1000, 50}); });
      CHECK(!a.selection.get());
      CHECK(!b.selection.get());
    }
    SECTION("chosen with an area")
    {
      f.drag({150, 60}, {600, 150});
      CHECK(a.selection.get());
      CHECK(b.selection.get());
      f.drag({150, 60}, {600, 80});
      CHECK(a.selection.get());
      CHECK(!b.selection.get());
      onOther([&] { f.drag({600, 60}, {150, -30}); });
      CHECK(a.selection.get());
      CHECK(b.selection.get());
    }
    SECTION("moved, each by as many tracks")
    {
      selectBoth(Qt::Key_Shift);
      f.step("in time", [&] { f.drag({300, 50}, {400, 50}); }, [&] {
        INFO(a.start().msec());
        // The grid may attract it
        CHECK(std::abs(a.start().msec() - 300) <= 20.);
        CHECK(b.start() - a.start() == ms(200));
      });
      selectBoth(Qt::Key_Shift);
      f.step("one lower, at the same date", [&] {
        f.drag({300, 50}, {300, 150});
      }, [&] {
        CHECK(f.track.clips.empty());
        REQUIRE(f.other.clips.size() == 1);
        REQUIRE(third.clips.size() == 1);
        CHECK(near(f.other.clips.begin()->start(), 200));
        CHECK(near(third.clips.begin()->start(), 400));
        CHECK(f.other.clips.begin()->selection.get());
        CHECK(third.clips.begin()->selection.get());
      });
    }
    SECTION("not moved when one has nowhere to go")
    {
      selectBoth(Qt::Key_Shift);
      const auto before = f.saved();
      const auto index = f.doc.commandStack().currentIndex();
      f.drag({300, 50}, {350, 250});
      onOther([&] { f.drag({450, 50}, {500, 150 - 200}); });
      f.hold(Qt::Key_Control, true);
      f.drag({300, 50}, {350, 250});
      f.hold(Qt::Key_Control, false);
      CHECK(f.doc.commandStack().currentIndex() == index);
      CHECK(f.saved() == before);
    }
    SECTION("copied by dragging")
    {
      selectBoth(Qt::Key_Shift);
      f.step("one lower", [&] {
        f.hold(Qt::Key_Control, true);
        f.drag({300, 50}, {300, 150});
        f.hold(Qt::Key_Control, false);
      }, [&] {
        CHECK(f.track.clips.size() == 1);
        CHECK(f.other.clips.size() == 2);
        CHECK(third.clips.size() == 1);
      });
    }
    SECTION("only the one which is dragged is copied when it is not selected")
    {
      f.click({300, 50});
      f.step("copy", [&] {
        f.hold(Qt::Key_Control, true);
        onOther([&] { f.drag({450, 50}, {850, 50}); });
        f.hold(Qt::Key_Control, false);
      }, [&] {
        CHECK(f.track.clips.size() == 1);
        CHECK(f.other.clips.size() == 2);
      });
    }
    SECTION("the key mutes all, or none when all are")
    {
      f.click({300, 50});
      f.key(Qt::Key_M);
      REQUIRE(a.muted() != b.muted());
      selectBoth(Qt::Key_Shift);
      f.step("mute", [&] { f.key(Qt::Key_M); }, [&] {
        CHECK(a.muted());
        CHECK(b.muted());
      });
      f.key(Qt::Key_M);
      f.step("unmute", [&] { f.key(Qt::Key_M); }, [&] {
        CHECK(!a.muted());
        CHECK(!b.muted());
      });
    }
    SECTION("with the keys")
    {
      selectBoth(Qt::Key_Shift);
      f.step("mute", [&] { f.key(Qt::Key_M); }, [&] {
        CHECK(a.muted());
        CHECK(b.muted());
      });
      selectBoth(Qt::Key_Shift);
      f.step("duplicate", [&] { f.key(Qt::Key_D, Qt::ControlModifier); }, [&] {
        REQUIRE(f.track.clips.size() == 2);
        REQUIRE(f.other.clips.size() == 2);
        // Together: they stay as far from each other
        CHECK(near(f.track.clipsByDate()[1]->start(), 500));
        CHECK(near(f.other.clipsByDate()[1]->start(), 700));
      });
      selectBoth(Qt::Key_Shift);
      f.step("remove", [&] { f.a.presenter->remove(); }, [&] {
        CHECK(f.track.clips.empty());
        CHECK(f.other.clips.empty());
      });
      selectBoth(Qt::Key_Shift);
      f.step("cut", [&] { f.a.presenter->cut(); }, [&] {
        CHECK(f.track.clips.empty());
        CHECK(f.other.clips.empty());
      });
      f.step("paste, on the track clicked and on the next", [&] {
        onOther([&] { f.click({1000, 50}); });
        f.b.presenter->paste();
      }, [&] {
        CHECK(f.track.clips.size() == 1);
        REQUIRE(f.other.clips.size() == 2);
        REQUIRE(third.clips.size() == 1);
        const auto pasted = f.other.clipsByDate()[1]->start();
        CHECK(third.clips.begin()->start() - pasted == ms(200));
      });
      const auto tracks = [&] {
        std::vector<Track::Model*> res;
        for(auto& proc : score::test::base_interval(f.doc).processes)
          if(auto t = qobject_cast<Track::Model*>(&proc))
            res.push_back(t);
        return res;
      };
      f.step("paste, with a track less than what was copied", [&] {
        layer.presenter->paste();
      }, [&] {
        CHECK(third.clips.size() == 1);
        const auto all = tracks();
        REQUIRE(all.size() == 4);
        const auto made = ossia::find_if(
            all, [&](auto t) { return t != &f.track && t != &f.other && t != &third; });
        REQUIRE((*made)->clips.size() == 1);
        CHECK((*made)->clips.begin()->start() - third.clips.begin()->start() == ms(200));
      });
      CHECK(tracks().size() == 3);

      QGraphicsSceneHoverEvent over{QEvent::GraphicsSceneHoverMove};
      over.setPos({1400, 50});
      f.scene.sendEvent(f.b.view, &over);
      f.step("paste, where the mouse is", [&] { f.a.presenter->paste(); }, [&] {
        CHECK(f.track.clips.size() == 1);
        REQUIRE(f.other.clips.size() == 2);
        CHECK(near(f.other.clipsByDate()[1]->start(), 1400));
        CHECK(third.clips.size() == 1);
      });
    }
    SECTION("with the actions of the main view")
    {
      auto& main
          = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
                f.doc)
                ->view()
                .view();
      if(!score::test::showAndActivate(*main.window()))
        SKIP("the window cannot be activated here");
      const auto act = [&]<typename A>(std::type_identity<A>) {
        main.setFocus();
        auto& action = *f.ctx.app.actions.action<A>().action();
        CHECK(action.isEnabled());
        action.trigger();
      };
      QApplication::clipboard()->setText("before");
      selectBoth(Qt::Key_Shift);
      act(std::type_identity<Actions::CopyContent>{});
      CHECK(copiedRows(readJson(QApplication::clipboard()->text().toUtf8())) == 2);
      QApplication::clipboard()->setText("before");
      f.step("cut", [&] { act(std::type_identity<Actions::CutContent>{}); }, [&] {
        CHECK(f.track.clips.empty());
        CHECK(f.other.clips.empty());
      });
      CHECK(copiedRows(readJson(QApplication::clipboard()->text().toUtf8())) == 2);
      selectBoth(Qt::Key_Shift);
      f.step("remove", [&] { act(std::type_identity<Actions::RemoveElements>{}); }, [&] {
        CHECK(f.track.clips.empty());
        CHECK(f.other.clips.empty());
      });
      // What is not a clip next to it is not for the track
      selectBoth(Qt::Key_Shift);
      Selection s{f.ctx.selectionStack.currentSelection()};
      s.append(third);
      score::SelectionDispatcher{f.ctx.selectionStack}.select(s);
      CHECK(!f.a.presenter->edits(third));
      CHECK(f.a.presenter->edits(*f.other.clips.begin()));
    }
  });
}

TEST_CASE("The clips of a scene go on a track each", "[clips][launcher][gui][drop]")
{
  inFixture([](Fixture& f) {
    auto& launcher = static_cast<Launcher::Model&>(*score::test::add_process(
        f.doc,
        score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Launcher::Model>::get().impl()),
        {}));
    Scenario::Command::Macro m{new Command::EditLauncher, f.ctx};
    Launcher::Grid g{m, launcher};
    std::vector<Id<LauncherClip>> ids;
    for(int lane = 0; lane < 3; lane++)
    {
      const auto [l, s] = g.cell({lane, 0});
      ids.push_back(g.edit.create(launcher, l, s, ms(300)));
    }
    m.submit(new Command::AddClips{g.edit.finish()});
    m.commit();
    const auto copy = [&](std::size_t count) {
      std::vector<LauncherClip*> clips;
      for(std::size_t i = 0; i < count; i++)
        clips.push_back(&launcher.clips.at(ids[i]));
      JSONReader r;
      copyCells(r, clips);
      return r.toByteArray();
    };
    const auto dropOn = [&](TrackLayer& layer, std::size_t count) {
      QMimeData mime;
      mime.setData(clipsMimeType, copy(count));
      QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
      ev.setMimeData(&mime);
      ev.setPos({500, 50});
      ev.setScenePos(layer.view->mapToScene(QPointF{500, 50}));
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      f.scene.sendEvent(layer.view, &ev);
    };
    f.step("with enough tracks", [&] { dropOn(f.a, 2); }, [&] {
      REQUIRE(f.track.clips.size() == 1);
      REQUIRE(f.other.clips.size() == 1);
      CHECK(near(f.track.clips.begin()->start(), 500));
      CHECK(f.track.clips.begin()->start() == f.other.clips.begin()->start());
      CHECK(f.other.clips.begin()->layer() == 0);
      CHECK(f.other.clips.begin()->selection.get());
    });
    f.step("with some more to make", [&] { dropOn(f.b, 3); }, [&] {
      CHECK(f.track.clips.empty());
      CHECK(f.other.clips.size() == 1);
      int made = 0;
      for(auto& proc : score::test::base_interval(f.doc).processes)
        if(auto t = qobject_cast<Track::Model*>(&proc);
           t && t != &f.track && t != &f.other)
          made += t->clips.size() == 1;
      CHECK(made == 2);
    });
  });
}

TEST_CASE("What is put in the content of a clip leaves it", "[clips][gui][forward]")
{
  inFixture([](Fixture& f) {
    using Process::PortType;
    auto& c = f.clip(200, 300);
    const auto midi = Metadata<ConcreteKey_k, Midi::ProcessModel>::get();
    const auto notes = [](const Track::Model& t) {
      return ossia::count_if(t.outlets(), [](auto o) {
        return o->type() == PortType::Midi && o->propagate();
      });
    };
    const auto add = [&](const Scenario::IntervalModel& to) {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      m.createProcessInNewSlot(to, midi, {});
      m.commit();
    };
    f.step("added", [&] { add(c.content()); }, [&] {
      REQUIRE(score::test::played_by(c.content()).size() == 1);
      CHECK(Process::isCabledToOutputs(
          *score::test::played_by(c.content()).front()->outlets()[0]));
      CHECK(notes(f.track) == 1);
    });
    add(c.content());
    auto& outlet = *score::test::played_by(c.content()).front()->outlets()[0];
    Process::setPropagates(outlet, false, f.ctx);
    f.step("only the new one", [&] { add(c.content()); }, [&] {
      CHECK(!Process::isMarkedPropagated(outlet));
      CHECK(score::test::played_by(c.content()).size() == 2);
    });
    auto& base = score::test::base_interval(f.doc);
    f.step("not outside of clips", [&] { add(base); }, [&] {
      for(auto& proc : base.processes)
        if(proc.concreteKey() == midi)
          CHECK(!proc.outlets()[0]->propagate());
    });
    auto& target = f.clip(f.other, 0, 300).content();
    score::SelectionDispatcher{f.ctx.selectionStack}.select(
        *score::test::played_by(c.content()).front());
    f.step("pasted", [&] {
      JSONReader r;
      REQUIRE(Scenario::copySelectedProcesses(r, f.ctx));
      auto copy = readJson(r.toByteArray());
      Scenario::Command::Macro m{new Scenario::Command::PasteProcessesMacro, f.ctx};
      m.pasteProcesses(target, copy, ExpandMode::GrowShrink, {});
      m.commit();
    }, [&] {
      CHECK(score::test::played_by(target).size() == 1);
      CHECK(notes(f.other) == 1);
    });
  });
}

TEST_CASE("A clip cannot slip out of what it plays", "[clips][gui][slip]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    f.drag({499, 50}, {400, 50});
    const auto length = c.clip().settings().length;
    const auto alt = [&](QPointF to, Qt::KeyboardModifiers mods) {
      const auto keys = [](QEvent::Type t, Qt::KeyboardModifiers m) {
        QWindowSystemInterface::handleKeyEvent(nullptr, t, Qt::Key_Alt, m);
        QWindowSystemInterface::flushWindowSystemEvents();
      };
      keys(QEvent::KeyPress, mods);
      f.drag({300, 50}, to);
      keys(QEvent::KeyRelease, Qt::NoModifier);
    };
    const auto start = [&] { return c.clip().settings().contentStart; };
    f.step("some", [&] { alt({270, 50}, Qt::AltModifier); }, [&] {
      CHECK(near(start(), 30));
    });
    f.step("to its end", [&] { alt({50, 50}, Qt::AltModifier); }, [&] {
      CHECK(start() + length == c.clip().contentDuration());
    });
    f.step("further with Ctrl", [&] {
      alt({50, 50}, Qt::AltModifier | Qt::ControlModifier);
    }, [&] { CHECK(near(start(), 250)); });
    alt({270, 50}, Qt::AltModifier);
    f.step("to its start", [&] { alt({500, 50}, Qt::AltModifier); }, [&] {
      CHECK(std::abs(start().msec()) < 0.001);
    });
  });
}

TEST_CASE("A track is played from where its menu is asked", "[clips][gui][menus]")
{
  inFixture([](Fixture& f) {
    f.clip(200, 300);
    auto& execution
        = f.ctx.app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
              .execution();
    for(const QPointF at : {QPointF{350, 50}, QPointF{1200, 50}})
    {
      Process::LayerContextMenuManager mgr;
      QMenu menu;
      f.a.presenter->fillContextMenu(menu, {}, f.a.view->mapToScene(at), mgr);
      const auto actions = menu.actions();
      const auto it = ossia::find_if(
          actions, [](auto act) { return act->text() == "Play from here"; });
      REQUIRE(it != actions.end());
      std::optional<TimeVal> asked;
      const auto listens = QObject::connect(
          &execution, &Scenario::ScenarioExecution::playIntervalAtDate, &menu,
          [&](Scenario::IntervalModel* itv, const TimeVal& t) {
        CHECK(itv == f.track.parent());
        asked = t;
      });
      (*it)->trigger();
      QObject::disconnect(listens);
      REQUIRE(asked);
      CHECK(near(*asked, at.x()));
      execution.stopDocument();
      score::test::spin(100);
    }
  });
}

TEST_CASE("The whole score is played from a place in a track", "[clips][gui][menus][playback]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    const auto& ctx = doc->context();
    // The audio engine the application starts with is up: its start would
    // stop what plays.
    score::test::spin(1000);
    auto& exec = app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto& root = score::test::base_interval(*doc);

    // 2 s in the score, then 1 s in the box there
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    const auto box = [&](const Scenario::ProcessModel& in, double from, double to) -> auto& {
      auto& before = m.createIntervalAfter(
          in, in.startEvent().states().front(), Scenario::Point{ms(from), 0.3});
      return m.createIntervalAfter(
          in, before.endState(), Scenario::Point{ms(to), 0.3});
    };
    auto& outer = box(score::test::base_scenario(*doc), 2000, 60000);
    auto& inside = m.createProcessInNewSlot<Scenario::ProcessModel>(outer, {});
    auto& inner = box(inside, 1000, 50000);
    auto& track = m.createProcessInNewSlot<Track::Model>(inner, {});
    m.commit();
    outer.duration.setSpeed(2.);
    inner.duration.setSpeed(0.5);

    auto& pres = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    QGraphicsScene scene;
    QGraphicsView gv{&scene};
    QGraphicsRectItem item{QRectF{0., 0., 2000., 500.}};
    scene.addItem(&item);
    const auto trigger = [&](Track::Model& on, const QString& what) {
      TrackLayer layer{on, pres.context(), &item, 0.};
      Process::LayerContextMenuManager mgr;
      QMenu menu;
      layer.presenter->fillContextMenu(
          menu, {}, layer.view->mapToScene(QPointF{400., 50.}), mgr);
      const auto actions = menu.actions();
      const auto it
          = ossia::find_if(actions, [&](auto act) { return act->text() == what; });
      if(it == actions.end() || !(*it)->isEnabled())
        return false;
      (*it)->trigger();
      return true;
    };
    const auto inTrack = [&] {
      return inner.duration.defaultDuration().msec() * inner.duration.playPercentage();
    };
    const auto rootPlays = [&] {
      REQUIRE(score::test::spin_until([&] { return exec.has_execution() && inTrack() > 0.; }));
      CHECK(exec.execution_interval() == &root);
      CHECK(exec.execution_time().msec() >= 3400.);
      CHECK(exec.execution_time().msec() < 3400. + 3000.);
      CHECK(inTrack() >= 390.);
      CHECK(inTrack() < 400. + 1500.);
    };
    const auto stop = [&] {
      exec.request_stop();
      REQUIRE(score::test::spin_until([&] { return !exec.has_execution(); }));
      score::test::spin(100);
    };

    // Whatever is shown
    for(auto shown : {&root, &inner})
    {
      pres.setDisplayedInterval(shown);
      score::test::spin(200);
      REQUIRE(trigger(track, "Play the score from here"));
      rootPlays();
      stop();

      // Only the box plays, then everything
      REQUIRE(trigger(track, "Play from here"));
      REQUIRE(score::test::spin_until([&] { return exec.has_execution(); }));
      CHECK(exec.execution_interval() == &inner);
      REQUIRE(trigger(track, "Play the score from here"));
      rootPlays();
      // It goes there again
      score::test::spin(300);
      REQUIRE(trigger(track, "Play the score from here"));
      score::test::spin(200);
      rootPlays();
      stop();
    }

    // It is what the other one does there
    Scenario::Command::Macro m2{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    auto& top = m2.createProcessInNewSlot<Track::Model>(root, {});
    m2.commit();
    CHECK(!trigger(top, "Play the score from here"));
    scene.removeItem(&item);
  });
}

TEST_CASE("A trigger is fired by its sign in a full view", "[gui][fullview]")
{
  inFixture([](Fixture& f) {
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    auto& scenario = score::test::base_scenario(f.doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    auto& itv = m.createBox(scenario, ms(1000), ms(3000), 0.2);
    m.commit();
    auto& sync = Scenario::startTimeSync(itv, scenario);
    sync.setActive(true);
    pres.setDisplayedInterval(&itv);
    score::test::spin(200);
    const auto signs = pres.view().scene().items();
    const auto sign = ossia::find_if(signs, [](const QGraphicsItem* item) {
      return item->type() == Scenario::ItemType::Trigger && item->isVisible();
    });
    REQUIRE(sign != signs.end());

    int asked{};
    QObject::connect(
        &sync, &Scenario::TimeSyncModel::triggeredByGui, &sync, [&] { asked++; });
    auto& view = pres.view().view();
    const auto& line = *pres.displayedIntervalPresenter()->view();
    for(const QPointF on : {QPointF{4., 6.}, QPointF{10., 6.}, QPointF{15., 6.}})
    {
      score::test::mouseClick(
          *view.viewport(), view.mapFromScene(line.mapToScene(300., 0.)));
      score::test::spin(50);
      CHECK(itv.selection.get());
      asked = 0;
      score::test::mouseClick(
          *view.viewport(), view.mapFromScene((*sign)->mapToScene(on)));
      CHECK(asked == 1);
    }
  });
}

TEST_CASE("The labels of the ends of a clip are seen in its full view", "[clips][gui][fullview]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    const auto label = [&](const Scenario::TimeSyncModel& sync) -> QRectF {
      for(auto item : pres.view().scene().items())
        if(item->type() == Scenario::ItemType::TimeSync
           && &static_cast<Scenario::TimeSyncView*>(item)->presenter().model() == &sync)
          for(auto child : item->childItems())
            if(auto text = dynamic_cast<score::SimpleTextItem*>(child))
              return text->mapRectToScene(text->boundingRect());
      return {};
    };
    for(auto sync : {&c.clip().startTimeSync(), &c.clip().endTimeSync()})
    {
      sync->metadata().setLabel("label");
      REQUIRE(!label(*sync).isEmpty());
      const auto alone = label(*sync);
      CHECK(alone.top() >= 0.);
      sync->setActive(true);
      CHECK(label(*sync).bottom() < alone.bottom());
      sync->metadata().setLabel("another");
      CHECK(label(*sync).bottom() < alone.bottom());
      sync->setActive(false);
      CHECK(label(*sync).bottom() == alone.bottom());
    }
  });
}

TEST_CASE(
    "What a clip plays, its start and its end are selected in its full view",
    "[clips][gui][fullview]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);

    auto& scene = pres.view().scene();
    const auto viewOf = [&](const Scenario::StateModel& st) -> QGraphicsItem* {
      for(auto item : scene.items())
        if(item->type() == Scenario::ItemType::State
           && &static_cast<Scenario::StateView*>(item)->presenter().model() == &st)
          return item;
      return nullptr;
    };
    const auto click = [&](QPointF at) {
      auto& view = pres.view().view();
      score::test::mouseClick(*view.viewport(), view.mapFromScene(at));
      score::test::spin(50);
    };
    const auto selected = [&] {
      std::vector<const QObject*> res;
      for(const auto& obj : f.ctx.selectionStack.currentSelection())
        res.push_back(obj.data());
      return res;
    };
    using objects = std::vector<const QObject*>;

    auto& start = c.clip().startState();
    auto& end = c.clip().endState();
    const auto startView = viewOf(start), endView = viewOf(end);
    REQUIRE(startView);
    REQUIRE(endView);
    const auto index = f.doc.commandStack().currentIndex();

    click(endView->scenePos());
    CHECK(selected() == objects{&end});
    CHECK(end.selection.get());
    click(startView->scenePos());
    CHECK(selected() == objects{&start});
    CHECK_FALSE(end.selection.get());

    // They have the conditions and the triggers of any state
    auto& actions = f.ctx.app.actions;
    CHECK(actions.action<Actions::AddTrigger>().action()->isEnabled());
    for(const auto [state, sync] :
        {std::pair{startView, &c.clip().startTimeSync()},
         std::pair{endView, &c.clip().endTimeSync()}})
    {
      click(state->scenePos());
      actions.action<Actions::AddTrigger>().action()->trigger();
      CHECK(sync->active());
      CHECK(c.content().duration.isRigid() == (state == startView));
      score::test::spin(50);
      const auto signs = scene.items();
      const auto sign = ossia::find_if(signs, [&](const QGraphicsItem* item) {
        return item->type() == Scenario::ItemType::Trigger && item->isVisible();
      });
      REQUIRE(sign != signs.end());
      int asked{};
      const auto con = QObject::connect(
          sync, &Scenario::TimeSyncModel::triggeredByGui, sync, [&] { asked++; });
      for(const QPointF on : {QPointF{4., 6.}, QPointF{10., 6.}, QPointF{15., 6.}})
      {
        // The interval is then over the signs
        const auto line = (startView->scenePos() + endView->scenePos()) / 2.;
        click(line);
        CHECK(selected() == objects{&c.content()});
        asked = 0;
        click((*sign)->mapToScene(on));
        CHECK(asked == 1);
        CHECK(selected() == objects{sync});
      }
      QObject::disconnect(con);
      click(state->scenePos());
      actions.action<Actions::RemoveTrigger>().action()->trigger();
      CHECK_FALSE(sync->active());
      CHECK(c.content().duration.isRigid());
      f.doc.commandStack().undo();
      f.doc.commandStack().undo();
    }
    click(startView->scenePos());
    CHECK(actions.action<Actions::AddCondition>().action()->isEnabled());
    for(const auto [state, event] :
        {std::pair{startView, &c.clip().startEvent()},
         std::pair{endView, &c.clip().endEvent()}})
    {
      click(state->scenePos());
      actions.action<Actions::AddCondition>().action()->trigger();
      CHECK(event->active());
      score::test::spin(50);
      const QGraphicsItem* sign{};
      for(auto item : scene.items())
        if(item->type() == Scenario::ItemType::Condition
           && &static_cast<const Scenario::EventView*>(item->parentItem())
                      ->presenter()
                      .model()
                  == event)
          sign = item;
      REQUIRE(sign);
      REQUIRE(sign->isVisible());
      for(const QPointF on : {QPointF{3.5, 6.}, QPointF{8., 3.}})
      {
        click(state->scenePos());
        click(sign->mapToScene(on));
        CHECK(selected() == objects{event});
      }
      actions.action<Actions::RemoveCondition>().action()->trigger();
      CHECK_FALSE(event->active());
      f.doc.commandStack().undo();
      f.doc.commandStack().undo();
    }

    auto& shown = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
    const auto line = shown.view()->mapToScene(QPointF{shown.view()->defaultWidth() / 2, 1});
    click(line);
    CHECK(selected() == objects{&c.content()});
    CHECK(f.doc.commandStack().currentIndex() == index);
  });
}

TEST_CASE("An open clip is edited in its ruler", "[clips][gui][fullview]")
{
  const double zoomed = GENERATE(1., 2.5);
  const bool scrolled = GENERATE(false, true);
  CAPTURE(zoomed, scrolled);
  inFixture([&](Fixture& f) {
    using Part = ClipRow::Part;
    auto& c = f.clip(1000, 2000);
    auto s = c.clip().settings();
    s.contentStart = ms(400);
    s.length = ms(1200);
    s.setFadeIn(ms(200));
    s.setFadeOut(ms(300));
    c.clip().setSettings(s);
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      m.createProcessInNewSlot(
          c.content(), Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }

    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    auto& shown = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
    const auto row = dynamic_cast<ClipRow*>(shown.playedRow());
    REQUIRE(row);
    CHECK(shown.topMargin() == Scenario::FullViewTopMargin);

    auto& view = pres.view().view();
    if(zoomed != 1.)
    {
      auto& map = pres.view().minimap();
      const double perMsec = map.width() / c.content().duration.guiDuration().msec();
      map.modifyHandles(300. * perMsec, (300. + 2000. / zoomed) * perMsec);
      score::test::spin(100);
    }
    if(scrolled)
    {
      c.content().setSlotHeight({0, Scenario::Slot::FullView}, 3000.);
      score::test::spin(100);
      view.verticalScrollBar()->setValue(700);
      score::test::spin(50);
      REQUIRE(view.visibleRect().top() > 600.);
    }
    // They stay in place
    CHECK(view.visibleRect().contains(
        row->mapRectToScene(row->handle(ClipRow::Part::Start))));

    const double px = row->window().width() / 1200.;
    REQUIRE(px > 0.);
    const auto send = [&](QEvent::Type type, QPointF at, Qt::KeyboardModifiers mods) {
      const bool moves = type == QEvent::MouseMove;
      score::test::mouseEvent(
          *view.viewport(), type, view.mapFromScene(row->mapToScene(at)),
          moves ? Qt::NoButton : Qt::LeftButton,
          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, mods);
      score::test::spin(10);
    };
    const auto drag = [&](QPointF from, QPointF by) {
      send(QEvent::MouseButtonPress, from, Qt::ControlModifier);
      send(QEvent::MouseMove, from + by / 2., Qt::ControlModifier);
      send(QEvent::MouseMove, from + by, Qt::ControlModifier);
      send(QEvent::MouseButtonRelease, from + by, Qt::ControlModifier);
    };
    auto& stack = f.doc.commandStack();
    const auto near = [&](TimeVal a, double b) {
      INFO(a.msec() << " " << b);
      CHECK(std::abs(a.msec() - b) <= 2. / px);
    };
    // One undo step, which gives back what was there
    const auto once = [&](Part part, QPointF by, auto check) {
      const auto before = c.placement();
      const auto index = stack.currentIndex();
      const auto at = row->handle(part).center();
      REQUIRE(row->hit(at) == part);
      drag(at, by);
      CHECK(stack.currentIndex() == index + 1);
      const auto after = c.placement();
      CHECK(after != before);
      check(after);
      stack.undo();
      CHECK(c.placement() == before);
      stack.redo();
      CHECK(c.placement() == after);
      stack.undo();
    };

    {
      const auto before = c.placement();
      const auto index = stack.currentIndex();
      const auto press = [&] {
        const auto at = row->handle(Part::End).center();
        send(QEvent::MouseButtonPress, at, Qt::ControlModifier);
        send(QEvent::MouseMove, at - QPointF{20., 0.}, Qt::ControlModifier);
        send(QEvent::MouseMove, at - QPointF{40., 0.}, Qt::ControlModifier);
        REQUIRE(c.placement() != before);
      };
      const auto kept = [&] {
        send(QEvent::MouseButtonRelease, {500., 5.}, Qt::ControlModifier);
        CHECK(c.placement() == before);
        CHECK(stack.currentIndex() == index);
      };
      press();
      row->ungrabMouse();
      kept();
      press();
      QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
      QApplication::sendEvent(&view, &escape);
      kept();
      press();
      const auto trimmed = c.placement();
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::AddScene{c.content(), QStringLiteral("a")});
      CHECK(c.placement() == trimmed);
      CHECK(stack.currentIndex() == index + 2);
      send(QEvent::MouseButtonRelease, {500., 5.}, Qt::ControlModifier);
      stack.undo();
      stack.undo();
      CHECK(c.placement() == before);
      pres.setDisplayedInterval(&c.content());
      score::test::spin(50);
    }

    once(Part::Start, {40., 0.}, [&](const Placement& p) {
      near(p.start, 1000. + 40. / px);
      near(p.settings.contentStart, 400. + 40. / px);
      CHECK(p.end() == ms(2200));
    });
    once(Part::End, {-40., 0.}, [&](const Placement& p) {
      CHECK(p.start == ms(1000));
      near(p.settings.length, 1200. - 40. / px);
    });
    // Between the flags, the content
    {
      const auto before = c.placement();
      const auto index = stack.currentIndex();
      const QPointF at{row->window().center().x() + 12., 4.};
      REQUIRE(row->hit(at) == Part::Content);
      drag(at, {20., 0.});
      CHECK(stack.currentIndex() == index + 1);
      near(c.placement().settings.contentStart, 400. + 20. / px);
      CHECK(c.placement().start == before.start);
      stack.undo();
      CHECK(c.placement() == before);

      // A click is not an edit
      drag(at, {});
      CHECK(stack.currentIndex() == index);
    }

    CHECK(row->hit({row->window().left() - 30., 9.}) == Part::None);

    // The loop has its bar only when there is one
    CHECK(row->handle(Part::LoopStart).isNull());
    s.end = EndMode::Loop;
    c.clip().setLoop(s, {ms(600), ms(1000)});
    c.clip().setSettings(s);
    const auto loops = [&](double start, double end) {
      return [&, start, end](const Placement& p) {
        const auto l = c.clip().loop(p.settings);
        near(l.start, start);
        near(l.end, end);
        CHECK(p.settings.length == ms(1200));
      };
    };
    once(Part::LoopStart, {30., 0.}, loops(600. + 30. / px, 1000.));
    once(Part::LoopEnd, {30., 0.}, loops(600., 1000. + 30. / px));
    once(Part::Loop, {-20., 0.}, loops(600. - 20. / px, 1000. - 20. / px));
    CHECK(row->hit(QPointF{row->handle(Part::Loop).center().x(), 3.}) == Part::Content);
    s.end = EndMode::Stop;
    c.clip().setSettings(s);

    // An edit made meanwhile ends the drag
    const auto at = row->handle(Part::End).center();
    send(QEvent::MouseButtonPress, at, Qt::ControlModifier);
    send(QEvent::MouseMove, at - QPointF{40., 0.}, Qt::ControlModifier);
    CHECK(c.clip().settings().length < ms(1200));
    const auto index = stack.currentIndex();
    EditBuilder edit{f.ctx};
    auto muted = edit.placement(c);
    muted.settings.length = ms(1200);
    muted.muted = true;
    edit.place(c, muted);
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Command::MuteClips{edit.finish()});
    CHECK(c.muted());
    CHECK(c.clip().settings().length == ms(1200));
    send(QEvent::MouseMove, at - QPointF{60., 0.}, Qt::ControlModifier);
    send(QEvent::MouseButtonRelease, at, Qt::ControlModifier);
    CHECK(c.clip().settings().length == ms(1200));
    CHECK(stack.currentIndex() == index + 2);
  });
}

TEST_CASE("An open clip keeps its row over the nodes", "[clips][gui][fullview][nodal]")
{
  inFixture([](Fixture& f) {
    using Part = ClipRow::Part;
    auto& c = f.clip(1000, 2000);
    auto s = c.clip().settings();
    s.contentStart = ms(400);
    s.length = ms(1200);
    s.setFadeIn(ms(200));
    s.setFadeOut(ms(300));
    c.clip().setSettings(s);

    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    const auto nodes = [&] {
      return ossia::get_if<Scenario::CentralNodalDisplay>(&pres.display());
    };
    auto& ruler = *pres.view().timeRuler().scene()->views().front();

    // Only what is played by something has a row
    pres.setNodalMode(true);
    score::test::spin(200);
    REQUIRE(nodes());
    CHECK_FALSE(nodes()->playedRow());
    CHECK(ruler.isHidden());
    pres.setNodalMode(false);

    pres.setDisplayedInterval(&c.content());
    pres.setNodalMode(true);
    score::test::spin(200);
    REQUIRE(nodes());
    const auto row = dynamic_cast<ClipRow*>(nodes()->playedRow());
    REQUIRE(row);
    CHECK_FALSE(ruler.isHidden());

    // All of it is there
    auto& view = pres.view().view();
    const auto shown = row->mapRectToScene(row->window());
    CHECK(view.visibleRect().contains(shown));
    CHECK(shown.width() > view.visibleRect().width() / 3.);

    auto& stack = f.doc.commandStack();
    const auto drag = [&](QPointF from, QPointF by, Qt::KeyboardModifiers mods) {
      const auto send = [&](QEvent::Type type, QPointF at) {
        score::test::mouseEvent(
            *view.viewport(), type, view.mapFromScene(at),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, mods);
        score::test::spin(10);
      };
      send(QEvent::MouseButtonPress, from);
      send(QEvent::MouseMove, from + by / 2.);
      send(QEvent::MouseMove, from + by);
      send(QEvent::MouseButtonRelease, from + by);
    };
    const auto once = [&](Part part, QPointF by, Qt::KeyboardModifiers mods, auto check) {
      INFO(int(part));
      const auto before = c.placement();
      const auto index = stack.currentIndex();
      drag(row->mapToScene(row->handle(part).center()), by, mods);
      REQUIRE(stack.currentIndex() == index + 1);
      CHECK(check(before.settings, c.placement().settings));
      stack.undo();
      CHECK(c.placement() == before);
    };
    once(Part::End, {-40., 0.}, Qt::ControlModifier, [](const auto& a, const auto& b) {
      return b.length < a.length;
    });
    // No fades: the nodes have no time
    CHECK_FALSE(row->overSlots().showsLine());

    // It is still whole once it is longer than its content
    s = c.clip().settings();
    s.end = EndMode::Loop;
    c.clip().setSettings(s);
    const double edge = view.visibleRect().right() - 2.;
    const auto end = row->mapToScene(row->handle(Part::End).center());
    drag(end, {edge - end.x(), 0.}, Qt::ControlModifier);
    CHECK(c.clip().settings().contentStart + c.clip().settings().length > ms(2000));
    CHECK(row->mapRectToScene(row->window()).right() < edge - 10.);

    pres.setNodalMode(false);
    score::test::spin(200);
    CHECK_FALSE(ruler.isHidden());
  });
}

TEST_CASE("An open clip is played from its ruler", "[clips][gui][fullview][nodal]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(1000, 2000);
    auto s = c.clip().settings();
    s.contentStart = ms(400);
    s.length = ms(1200);
    c.clip().setSettings(s);

    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    auto& view = pres.view().view();
    auto& execution
        = f.ctx.app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
              .execution();
    // The view of the ruler is only over it once it is shown
    view.window()->show();
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);

    // What a double-click in the ruler asks for, over a place of the row, when
    // the button is released over another
    const auto askedAt = [&](const Scenario::IntervalRow& row, double from, double to) {
      auto& ruler = *pres.view().timeRuler().scene()->views().front();
      auto& viewport = *ruler.viewport();
      const auto over = [&](double x) {
        const QPoint at = view.viewport()->mapToGlobal(
            view.mapFromScene(row.mapToScene(QPointF{x, 0.})));
        const QPoint res{viewport.mapFromGlobal(at).x(), viewport.height() / 2};
        REQUIRE(viewport.rect().contains(res));
        return res;
      };
      std::optional<TimeVal> asked;
      const auto listens = QObject::connect(
          &execution, &Scenario::ScenarioExecution::playIntervalAtDate, &ruler,
          [&](Scenario::IntervalModel* itv, const TimeVal& t) {
        CHECK(itv == &c.content());
        asked = t;
      });
      const auto send = [&](QEvent::Type type, double x, Qt::MouseButton button,
                            Qt::MouseButtons held) {
        const QPoint at = over(x);
        QMouseEvent ev{type,   QPointF(at), QPointF(viewport.mapToGlobal(at)),
                       button, held,        Qt::NoModifier};
        QCoreApplication::sendEvent(&viewport, &ev);
      };
      send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
      send(QEvent::MouseButtonRelease, from, Qt::LeftButton, Qt::NoButton);
      send(QEvent::MouseButtonDblClick, from, Qt::LeftButton, Qt::LeftButton);
      if(to != from)
      {
        REQUIRE(asked);
        asked.reset();
        send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
      }
      send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
      QObject::disconnect(listens);
      CHECK(c.content().duration.speed() == 1.);
      REQUIRE(asked);
      execution.stopDocument();
      score::test::spin(100);
      return *asked;
    };
    const auto check = [&](const char* where, const Scenario::IntervalRow* played) {
      INFO(where);
      const auto row = dynamic_cast<const ClipRow*>(played);
      REQUIRE(row);
      const auto window = row->window();
      // Of one pixel, the mouse has no more
      const double pixel = 1200. / window.width();
      const double start = window.left(), middle = window.center().x();
      CHECK(std::abs(askedAt(*row, start, start).msec() - 400.) <= 1.5 * pixel);
      CHECK(std::abs(askedAt(*row, middle, middle).msec() - 1000.) <= 1.5 * pixel);
      CHECK(std::abs(askedAt(*row, start, middle).msec() - 1000.) <= 1.5 * pixel);
    };
    const auto timeline = [&] {
      return dynamic_cast<Scenario::FullViewIntervalPresenter&>(
                 *pres.displayedIntervalPresenter())
          .playedRow();
    };
    const auto nodes = [&] {
      return ossia::get_if<Scenario::CentralNodalDisplay>(&pres.display());
    };

    // Most of the window fills the view, which is then scrolled
    const auto zoomIn = [&] {
      auto& map = pres.view().minimap();
      const double perMsec = map.width() / c.content().duration.guiDuration().msec();
      map.modifyHandles(300. * perMsec, 1700. * perMsec);
    };

    pres.view().minimap().setLargeView();
    score::test::spin(100);
    check("the timeline", timeline());

    zoomIn();
    score::test::spin(100);
    REQUIRE(view.visibleRect().x() > 0.);
    check("the timeline, zoomed and scrolled", timeline());

    pres.setNodalMode(true);
    score::test::spin(200);
    REQUIRE(nodes());
    check("the nodes", nodes()->playedRow());
    nodes()->presenter->zoomBy(2.);
    nodes()->presenter->panBy({150., 80.});
    score::test::spin(50);
    check("the nodes, zoomed and moved", nodes()->playedRow());
    pres.setZoomRatio(pres.zoomRatio() * 2.);
    score::test::spin(50);
    check("the nodes, after a zoom of the timeline", nodes()->playedRow());

    pres.setNodalMode(false);
    score::test::spin(200);
    zoomIn();
    score::test::spin(100);
    check("the timeline again", timeline());
  });
}

TEST_CASE("In an open clip, the mouse takes the nearest", "[clips][gui][fullview][curve]")
{
  inFixture([](Fixture& f) {
    const bool inClip = GENERATE(true, false);
    INFO("in a clip: " << inClip);
    auto& c = f.clip(1000, 2000);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    auto& interval = inClip ? c.content() : pres.displayedInterval();
    Process::ProcessModel* added{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      added = m.createProcessInNewSlot(
          interval, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(added);
    auto& curve
        = safe_cast<Automation::ProcessModel&>(*added).curve();
    pres.setDisplayedInterval(&interval);
    score::test::spin(200);

    auto& scene = pres.view().scene();
    const auto viewOf = [&](const Curve::PointModel& pt) -> Curve::PointView* {
      for(auto item : scene.items())
        if(item->type() == Curve::PointView::Type)
          if(auto v = static_cast<Curve::PointView*>(item); &v->model() == &pt)
            return v;
      return nullptr;
    };
    const auto place = [&](double at, double gap) {
      std::vector<Curve::SegmentData> segs;
      const double x[]{0., at, at + gap, 1.};
      for(int i = 0; i < 3; i++)
      {
        Curve::SegmentData d;
        d.id = Id<Curve::SegmentModel>{100 + i};
        d.start = {x[i], 0.5};
        d.end = {x[i + 1], 0.5};
        if(i > 0)
          d.previous = Id<Curve::SegmentModel>{99 + i};
        if(i < 2)
          d.following = Id<Curve::SegmentModel>{101 + i};
        d.type = Metadata<ConcreteKey_k, Curve::PowerSegment>::get();
        d.specificSegmentData = QVariant::fromValue(Curve::PowerSegmentData{1.});
        segs.push_back(std::move(d));
      }
      curve.fromCurveData(segs);
      score::test::spin(20);
    };
    place(0.1, 0.1);
    const auto pointAt = [&](std::size_t i) -> const Curve::PointModel& {
      auto pts = curve.points();
      std::vector<const Curve::PointModel*> sorted(pts.begin(), pts.end());
      std::sort(sorted.begin(), sorted.end(), [](auto a, auto b) {
        return a->pos().x() < b->pos().x();
      });
      return *sorted.at(i);
    };
    {
      const auto a = viewOf(pointAt(1)), b = viewOf(pointAt(2));
      REQUIRE(a);
      REQUIRE(b);
      const double width = (b->scenePos().x() - a->scenePos().x()) / 0.1;
      place(200. / width, 8. / width);
    }

    auto& view = pres.view().view();
    const auto click = [&](QPointF at) {
      f.ctx.selectionStack.deselect();
      score::test::spin(10);
      score::test::mouseClick(*view.viewport(), view.mapFromScene(at));
      score::test::spin(50);
    };
    const auto middle = viewOf(pointAt(1))->scenePos() + QPointF{4., 0.};
    const auto hover = [&](QPointF at) {
      score::test::mouseEvent(
          *view.viewport(), QEvent::MouseMove, view.mapFromScene(at), Qt::NoButton,
          Qt::NoButton, Qt::NoModifier);
      score::test::spin(20);
    };
    // As when no curve had the focus yet
    f.ctx.app.guiApplicationPlugin<Curve::ApplicationPlugin>().editionSettings().setTool(
        Curve::Tool::Disabled);
    hover(middle - QPointF{3., 0.});
    CHECK(viewOf(pointAt(1))->lit() == inClip);
    // Elsewhere the first click only gives the focus to the curve
    if(!inClip)
      click(middle + QPointF{60., 30.});
    // Both are under the mouse
    click(middle - QPointF{2., 0.});
    const bool first = pointAt(1).selection.get();
    CHECK(first != pointAt(2).selection.get());
    click(middle + QPointF{2., 0.});
    const bool second = pointAt(2).selection.get();
    CHECK(second != pointAt(1).selection.get());
    if(inClip)
    {
      CHECK(first);
      CHECK(second);
    }
    else
    {
      // The one on top, as always
      CHECK(first != second);
    }

    // What would be taken is lit
    f.ctx.selectionStack.deselect();
    score::test::spin(10);
    hover(middle - QPointF{3., 0.});
    CHECK(viewOf(pointAt(1))->lit() == inClip);
    CHECK_FALSE(viewOf(pointAt(2))->lit());
    hover(middle + QPointF{3., 0.});
    CHECK_FALSE(viewOf(pointAt(1))->lit());
    CHECK(viewOf(pointAt(2))->lit() == inClip);
    hover(middle + QPointF{60., 0.});
    CHECK_FALSE(viewOf(pointAt(2))->lit());
    int lit = 0;
    for(auto item : scene.items())
      if(item->type() == Curve::SegmentView::Type)
        lit += static_cast<Curve::SegmentView*>(item)->lit();
    CHECK(lit == int(inClip));
  });
}

TEST_CASE("The fade of an open clip is over its slots", "[clips][gui][fullview][fade]")
{
  inFixture([](Fixture& f) {
    const bool video = GENERATE(false, true);
    INFO("a video: " << video);
    auto& c = f.clip(1000, 2000);
    auto s = c.clip().settings();
    s.setFadeIn(ms(1000));
    c.clip().setSettings(s);

    Automation::ProcessModel* automation{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      automation = safe_cast<Automation::ProcessModel*>(m.createProcessInNewSlot(
          c.content(), Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
      m.createProcessInNewSlot(
          c.content(),
          video ? Metadata<ConcreteKey_k, Gfx::Video::Model>::get()
                : Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(),
          {});
      m.commit();
    }
    auto& curve = automation->curve();
    Curve::SegmentData d;
    d.id = Id<Curve::SegmentModel>{100};
    d.start = {0., 0.5};
    d.end = {1., 0.5};
    d.type = Metadata<ConcreteKey_k, Curve::PowerSegment>::get();
    d.specificSegmentData = QVariant::fromValue(Curve::PowerSegmentData{1.});
    curve.fromCurveData({d});

    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    auto& shown = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
    const auto row = dynamic_cast<ClipRow*>(shown.playedRow());
    REQUIRE(row);
    auto& over = row->overSlots();
    REQUIRE(shown.getSlots().size() == 2);

    auto& view = pres.view().view();
    Qt::KeyboardModifiers mods{};
    const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button,
                          Qt::MouseButtons held) {
      score::test::mouseEvent(
          *view.viewport(), type, view.mapFromScene(over.mapToScene(at)), button, held,
          mods);
      score::test::spin(20);
    };
    const auto hover
        = [&](QPointF at) { send(QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton); };
    const auto drag = [&](QPointF from, QPointF by) {
      send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
      send(QEvent::MouseMove, from + by / 2., Qt::NoButton, Qt::LeftButton);
      send(QEvent::MouseMove, from + by, Qt::NoButton, Qt::LeftButton);
      send(QEvent::MouseButtonRelease, from + by, Qt::LeftButton, Qt::NoButton);
    };
    const auto line = over.line();
    const double fade = row->window().width() / 2.;
    auto& stack = f.doc.commandStack();
    const auto index = stack.currentIndex();

    // Over the sound or the video, which have nothing to take
    const auto onMedia = line.at(fade * 0.25);
    hover(onMedia + QPointF{0., 40.});
    CHECK(over.lit() == FadePoint::None);
    CHECK(over.showsLine());
    // Its points as in a track, the slope with Shift
    const auto once = [&](QPointF from, QPointF by, Qt::KeyboardModifiers held,
                          auto check) {
      if(held)
        f.hold(Qt::Key_Shift, true);
      mods = held;
      drag(from, by);
      mods = Qt::NoModifier;
      if(held)
        f.hold(Qt::Key_Shift, false);
      CHECK(stack.currentIndex() == index + 1);
      check(c.clip().settings());
      const auto after = c.clip().settings();
      stack.undo();
      CHECK(c.clip().settings() == s);
      stack.redo();
      CHECK(c.clip().settings() == after);
      stack.undo();
    };
    const double px = row->window().width() / 2000.;
    const auto near = [&](TimeVal t, double msecs) {
      CHECK(std::abs(t.msec() - msecs) <= 1.5 / px);
    };
    once(*line.point(FadePoint::In), {-37., 0.}, Qt::NoModifier,
         [&](const ClipSettings& now) { near(now.fadeIn, 1000. - 37. / px); });
    once(*line.point(FadePoint::Out), {-23., 0.}, Qt::NoModifier,
         [&](const ClipSettings& now) { near(now.fadeOut, 23. / px); });
    once(*line.point(FadePoint::Volume), {0., line.area().height() / 2.}, Qt::NoModifier,
         [&](const ClipSettings& now) {
      CHECK(now.gain == Catch::Approx(0.5).margin(0.02));
    });
    once(onMedia, {0., -30.}, Qt::ShiftModifier, [&](const ClipSettings& now) {
      CHECK(now.fadeInBend == Catch::Approx(60. / line.area().height()).margin(0.02));
      CHECK(now.fadeIn == ms(1000));
    });
    once(onMedia, {0., -30.}, Qt::NoModifier, [&](const ClipSettings& now) {
      CHECK(now.fadeInBend == Catch::Approx(60. / line.area().height()).margin(0.02));
      CHECK(now.fadeIn == ms(1000));
    });

    // A slope is pointed at, clicked, and stays as it is taken
    hover(onMedia);
    CHECK(over.lit() == FadePoint::InBend);
    CHECK(over.cursor().shape() == score::Skin::instance().CursorScaleV.shape());
    CHECK_FALSE(over.toolTip().isEmpty());
    f.ctx.selectionStack.deselect();
    drag(onMedia, {});
    CHECK(stack.currentIndex() == index);
    score::test::spin(50);
    CHECK(c.selection.get());
    hover(onMedia + QPointF{0., 40.});
    CHECK(over.lit() == FadePoint::None);
    CHECK(over.picked() == FadePoint::InBend);
    CHECK(over.showsLine());
    f.ctx.selectionStack.deselect();
    score::test::spin(50);
    CHECK(over.picked() == FadePoint::None);

    // Delete is about the fade that is lit, as in the track
    const auto pressDelete = [&] {
      QKeyEvent override{QEvent::ShortcutOverride, Qt::Key_Delete, Qt::NoModifier};
      override.ignore();
      QApplication::sendEvent(&view, &override);
      if(!override.isAccepted())
        return false;
      QKeyEvent press{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
      QApplication::sendEvent(&view, &press);
      return true;
    };
    drag(onMedia, {});
    score::test::spin(50);
    CHECK(pressDelete());
    CHECK(stack.currentIndex() == index + 1);
    CHECK(c.clip().settings().fadeIn == TimeVal::zero());
    CHECK(c.clip().settings().fadeInBend == 0.);
    CHECK(over.picked() == FadePoint::None);
    CHECK(c.selection.get());
    // Not taken anymore: it is about the clip
    CHECK_FALSE(pressDelete());
    stack.undo();
    CHECK(c.clip().settings() == s);

    // Where the automation has something, it is the one which is taken
    QPointF crossing;
    for(auto item : over.scene()->items())
      if(item->type() == Curve::SegmentView::Type)
        crossing.setY(over.mapFromItem(
            item, QPointF{0., item->boundingRect().height() / 2.}).y());
    for(double x = fade / 2.; x < fade; x += 0.25)
      if(std::abs(line.at(x).y() - crossing.y()) < 1.)
        crossing.setX(x);
    REQUIRE(crossing.x() > 0.);
    hover(crossing);
    CHECK_FALSE(over.showsLine());
    CHECK(over.pick(crossing, true) == FadePoint::None);
    send(QEvent::MouseButtonPress, crossing, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, crossing, Qt::LeftButton, Qt::NoButton);
    CHECK(curve.segments().begin()->selection.get());

    // Pointed at or selected
    f.ctx.selectionStack.deselect();
    hover(onMedia + QPointF{0., 40.});
    CHECK(over.showsLine());
    hover({onMedia.x(), over.boundingRect().bottom() + 60.});
    CHECK_FALSE(over.showsLine());
    score::SelectionDispatcher{f.ctx.selectionStack}.select(c.content());
    CHECK(over.showsLine());
    f.ctx.selectionStack.deselect();
    CHECK_FALSE(over.showsLine());
    score::SelectionDispatcher{f.ctx.selectionStack}.select(c);
    CHECK(over.showsLine());
    c.clip().setSettings([&] {
      auto plain = s;
      plain.setFadeIn(TimeVal::zero());
      return plain;
    }());
    CHECK_FALSE(over.showsLine());
  });
}

TEST_CASE("An open clip is an ordinary interval until something of it is used", "[clips][gui][fullview]")
{
  inFixture([](Fixture& f) {
    using Part = ClipRow::Part;
    auto& c = f.clip(200, 1000);
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      m.createProcessInNewSlot(
          c.content(), Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    const auto row = dynamic_cast<ClipRow*>(
        dynamic_cast<Scenario::FullViewIntervalPresenter&>(
            *pres.displayedIntervalPresenter())
            .playedRow());
    REQUIRE(row);
    auto& view = pres.view().view();
    const auto picture = [&] {
      QImage img{view.viewport()->size(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      view.scene()->render(&p, img.rect(), view.visibleRect());
      return img;
    };
    const auto hover = [&](QPointF scene) {
      score::test::mouseEvent(
          *view.viewport(), QEvent::MouseMove, view.mapFromScene(scene), Qt::NoButton,
          Qt::NoButton, Qt::NoModifier);
      score::test::spin(20);
    };
    const auto away = view.visibleRect().bottomRight() - QPointF{5., 5.};
    f.ctx.selectionStack.deselect();
    hover(away);
    const auto plain = picture();
    row->hide();
    row->overSlots().hide();
    CHECK(picture() == plain);
    row->show();
    row->overSlots().show();

    for(const auto part : {Part::Start, Part::End, Part::Loop})
      CHECK_FALSE(row->marked(part));
    // A flag is on the end of the line, once pointed at
    // Over the dot of its state
    const auto end = row->mapToScene(row->handle(Part::Start).topLeft() + QPointF{5., 1.});
    hover(end);
    CHECK(picture() != plain);
    hover(away);
    CHECK(picture() == plain);

    // The background is that of the clip
    const auto selected = [&] {
      const auto sel = f.ctx.selectionStack.currentSelection();
      return sel.size() == 1 && sel.at(0).data() == &c;
    };
    const auto clickAt = [&](QPointF scene) {
      f.ctx.selectionStack.deselect();
      score::test::mouseClick(*view.viewport(), view.mapFromScene(scene));
      score::test::spin(50);
    };
    clickAt(row->mapToScene(QPointF{row->window().center().x(), 2.}));
    CHECK(selected());
    clickAt(row->overSlots().mapToScene(row->overSlots().boundingRect().center()));
    CHECK_FALSE(selected());
    pres.setNodalMode(true);
    score::test::spin(200);
    clickAt(view.visibleRect().bottomRight() - QPointF{20., 20.});
    CHECK(selected());
    pres.setNodalMode(false);
    score::test::spin(200);
    f.ctx.selectionStack.deselect();
  });
}

TEST_CASE("L turns the loop of an open clip on and off", "[clips][gui][fullview]")
{
  inFixture([](Fixture& f) {
    using Part = ClipRow::Part;
    auto& c = f.clip(200, 1000);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    const auto row = dynamic_cast<ClipRow*>(
        dynamic_cast<Scenario::FullViewIntervalPresenter&>(
            *pres.displayedIntervalPresenter())
            .playedRow());
    REQUIRE(row);
    auto& view = pres.view().view();
    auto& stack = f.doc.commandStack();
    const auto index = stack.currentIndex();
    const auto key = [&] {
      QKeyEvent press{QEvent::KeyPress, Qt::Key_L, Qt::NoModifier};
      QApplication::sendEvent(&view, &press);
    };
    key();
    CHECK(c.clip().settings().end == EndMode::Loop);
    CHECK(row->marked(Part::Loop));
    CHECK(stack.currentIndex() == index + 1);
    key();
    CHECK(c.clip().settings().end == EndMode::Stop);
    CHECK(stack.currentIndex() == index + 2);
    stack.undo();
    CHECK(c.clip().settings().end == EndMode::Loop);
    stack.undo();
    CHECK_FALSE(row->marked(Part::Loop));
  });
}

TEST_CASE("The contents of an open clip share its height", "[clips][gui][fullview]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    const auto add = [&] {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      m.createProcessInNewSlot(
          c.content(), Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {});
      m.commit();
      score::test::spin(50);
    };
    add();
    add();
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    auto& shown = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
    const auto height = [&](std::size_t i) {
      return c.content().getSlotHeight({i, Scenario::Slot::FullView});
    };
    const auto fills = [&] {
      const double free = pres.view().view().viewport()->height() - shown.view()->height();
      CAPTURE(free, height(0));
      return free >= 0. && free < 80.;
    };
    CHECK(height(0) == height(1));
    CHECK(fills());
    // Of the view only
    for(const auto proc : score::test::played_by(c.content()))
      CHECK(proc->getSlotHeight() == Process::ProcessModel::DefaultSlotHeight);

    add();
    CHECK(height(0) == height(2));
    CHECK(fills());

    // Those set by hand stay
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::ResizeSlotVertically{
            c.content(), Scenario::SlotPath{c.content(), 1, Scenario::Slot::FullView},
            37.});
    CHECK(height(1) == 37.);
    pres.setDisplayedInterval(&pres.model().baseInterval());
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    CHECK(height(1) == 37.);
    CHECK(height(0) == height(2));
    CHECK(height(0) > 37.);
    f.doc.commandStack().undo();
    CHECK(height(1) == height(0));

    // Any other interval keeps its own
    pres.setDisplayedInterval(&pres.model().baseInterval());
    CHECK(pres.model().baseInterval().getSlotHeight({0, Scenario::Slot::FullView}) == pres.model().baseInterval().processes.begin()->getSlotHeight());
  });
}

TEST_CASE("In an open clip, the end of a note is easier to take", "[clips][gui][fullview]")
{
  inFixture([](Fixture& f) {
    const bool inClip = GENERATE(true, false);
    INFO("in a clip: " << inClip);
    auto& c = f.clip(1000, 2000);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    auto& interval = inClip ? c.content() : pres.displayedInterval();
    Process::ProcessModel* added{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      added = m.createProcessInNewSlot(
          interval, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(added);
    auto& midi = safe_cast<Midi::ProcessModel&>(*added);
    midi.setRange(60, 67);
    Midi::NoteData n;
    n.m_start = 0.1;
    n.m_duration = 0.1;
    n.m_pitch = 64;
    n.m_velocity = 100;
    auto note = new Midi::Note{Id<Midi::Note>{1}, n, &midi};
    midi.notes.add(note);
    pres.setDisplayedInterval(&interval);
    score::test::spin(200);

    auto& shown = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
    const Process::LayerView* layer{};
    for(const auto& slot : shown.getSlots())
      if(auto l = slot.getLayerSlot(); l && !l->layers.empty()
                                       && &l->layers.front().model() == &midi)
        layer = l->layers.front().mainView();
    REQUIRE(layer);
    const double width = midi.duration().toPixels(pres.zoomRatio());
    QPointF end;
    for(auto item : layer->childItems())
      if(std::abs(item->pos().x() - 0.1 * width) < 1.
         && item->shape().boundingRect().width() < 0.2 * width)
        end = item->mapToScene(
            QPointF{0.1 * width, item->shape().boundingRect().center().y()});
    REQUIRE(!end.isNull());

    auto& view = pres.view().view();
    const auto drag = [&](QPointF from, QPointF by) {
      auto& w = *view.viewport();
      const auto a = view.mapFromScene(from), b = view.mapFromScene(from + by);
      const auto mods = Qt::NoModifier;
      using namespace score::test;
      mouseEvent(w, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton, mods);
      mouseEvent(w, QEvent::MouseMove, b, Qt::NoButton, Qt::LeftButton, mods);
      mouseEvent(w, QEvent::MouseButtonRelease, b, Qt::LeftButton, Qt::NoButton, mods);
      spin(50);
    };
    const auto index = f.doc.commandStack().currentIndex();
    drag(end + QPointF{3., 0.}, {40., 0.});
    CHECK(note->start() == 0.1);
    if(inClip)
    {
      CHECK(note->duration() > 0.1);
      CHECK(f.doc.commandStack().currentIndex() == index + 1);
      f.doc.commandStack().undo();
      CHECK(note->duration() == 0.1);

      // What follows a loop in the content can be edited too
      n.m_start = 0.4;
      auto after = new Midi::Note{Id<Midi::Note>{2}, n, &midi};
      midi.notes.add(after);
      auto s = c.clip().settings();
      s.end = EndMode::Loop;
      s.length = ms(6000);
      c.clip().setLoop(s, {ms(0), ms(300)});
      c.clip().setSettings(s);
      score::test::spin(50);
      auto& over = dynamic_cast<ClipRow*>(shown.playedRow())->overSlots();
      REQUIRE(over.turnsFrom());
      CHECK(*over.turnsFrom() == Catch::Approx(ms(2000).toPixelsRaw(pres.zoomRatio())));
      drag(end + QPointF{0.3 * width - 40., 0.}, {40., 0.});
      CHECK(after->start() > 0.4);
    }
    else
    {
      // That is the background, as always
      CHECK(note->duration() == 0.1);
    }
  });
}

TEST_CASE(
    "The content of a clip says which part of it is played", "[clips][gui][fullview]")
{
  inFixture([](Fixture& f) {
    using parts = std::vector<std::pair<TimeVal, TimeVal>>;
    auto& c = f.clip(200, 1000);
    const auto set = [&](double from, double length, EndMode end) {
      auto s = c.clip().settings();
      s.contentStart = ms(from);
      s.length = ms(length);
      s.end = end;
      c.clip().setSettings(s);
    };
    using enum EndMode;
    CHECK(c.clip().unplayed().empty());
    set(200, 300, Stop);
    CHECK(c.clip().unplayed() == parts{{ms(0), ms(200)}, {ms(500), ms(1000)}});
    set(-100, 300, Stop);
    CHECK(c.clip().unplayed() == parts{{ms(200), ms(1000)}});
    set(200, 3000, Stop);
    CHECK(c.clip().unplayed() == parts{{ms(0), ms(200)}});
    set(200, 3000, Loop);
    CHECK(c.clip().unplayed().empty());
    set(800, 300, Loop);
    CHECK(c.clip().unplayed() == parts{{ms(100), ms(800)}});

    set(0, 1000, Stop);
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
    m.createProcessInNewSlot(
        c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {});
    m.commit();
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&c.content());
    score::test::spin(200);
    auto& shown = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
    const auto slot = shown.slotRect(*score::test::played_by(c.content()).front());
    REQUIRE(slot.height() > 40.);
    const auto grab = [&](QRectF r) {
      REQUIRE(r.width() > 4.);
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      pres.view().scene().render(&p, QRectF{img.rect()}, r);
      return img;
    };
    const auto draw = [&](double from, double to) {
      const double zoom = pres.zoomRatio();
      return grab(
          {ms(from).toPixelsRaw(zoom), slot.top() + 30.,
           (ms(to) - ms(from)).toPixelsRaw(zoom), slot.height() - 40.});
    };
    const auto header = [&] {
      const double height = Scenario::SlotHeader::headerHeight() - 1.;
      return grab({1., slot.top(), ms(400).toPixelsRaw(pres.zoomRatio()), height});
    };
    const auto name = header();
    const auto before = draw(50, 350);
    const auto after = draw(600, 900);
    set(0, 500, Stop);
    CHECK(draw(50, 350) == before);
    CHECK(draw(600, 900) != after);
    set(0, 1000, Stop);
    CHECK(draw(600, 900) == after);

    // The buttons and the name stay readable above what is not played
    set(450, 550, Stop);
    CHECK(draw(50, 350) != before);
    CHECK(header() == name);
  });
}

TEST_CASE("What is added from the library comes in sight", "[clips][gui][library]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& base = score::test::base_interval(*doc);
    for(int i = 0; i < 12; i++)
      Fixture::addTrack(*doc);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    score::test::spin(200);
    doc->selectionStack().pushNewSelection(Selection{&base});
    auto panel = app.findPanel<Library::ProcessPanel>();
    REQUIRE(panel);
    Library::ProcessData dat;
    dat.key = Metadata<ConcreteKey_k, Track::Model>::get();
    std::vector<Id<Process::ProcessModel>> had;
    for(auto& proc : base.processes)
      had.push_back(proc.id());
    panel->processWidget().processView().doubleClicked(dat);
    REQUIRE(base.processes.size() == had.size() + 1);
    const auto added = ossia::find_if(
        base.processes, [&](auto& p) { return !ossia::contains(had, p.id()); });
    score::test::spin(100);
    auto& shown = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
    const auto slot = shown.slotRect(*added);
    const auto seen = pres.view().visibleSceneRect();
    INFO(
        slot.top() << " " << slot.bottom() << " in " << seen.top() << " "
                   << seen.bottom());
    CHECK(slot.height() > 0.);
    CHECK(slot.top() >= seen.top() - 1.);
    CHECK(slot.bottom() <= seen.bottom() + 1.);
  });
}

TEST_CASE("A clip goes to a track of another interval", "[clips][gui][tracks]")
{
  inFixture([](Fixture& f) {
    const auto another = [&](int tracks) {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
      auto& scenar = score::test::base_scenario(f.doc);
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& itv = m.createIntervalAfter(scenar, from.id(), {ms(5000), 0.1});
      std::vector<Track::Model*> res;
      for(int i = 0; i < tracks; i++)
        res.push_back(safe_cast<Track::Model*>(m.createProcessInNewSlot(
            itv, Metadata<ConcreteKey_k, Track::Model>::get(), {})));
      m.commit();
      return res;
    };
    const auto far = another(2);
    // It starts 50 ms later
    TrackLayer upper{*far[0], f.pctx, &f.root, 200.};
    TrackLayer lower{*far[1], f.pctx, &f.root, 300.};
    upper.view->setX(50.);
    lower.view->setX(50.);
    f.clip(200, 300);
    f.clip(f.other, 1000, 100);

    f.step("move", [&] { f.drag({300, 50}, {337, 250}); }, [&] {
      CHECK(f.track.clips.empty());
      REQUIRE(far[0]->clips.size() == 1);
      // Under the mouse
      CHECK(near(far[0]->clips.begin()->start(), 187));
      CHECK(far[0]->clips.begin()->selection.get());
    });
    f.step("straight down", [&] { f.drag({300, 50}, {300, 350}); }, [&] {
      REQUIRE(far[1]->clips.size() == 1);
      CHECK(far[1]->clips.begin()->start() == ms(150));
    });
    f.step("copy", [&] {
      f.hold(Qt::Key_Control, true);
      f.drag({300, 50}, {337, 250});
      f.hold(Qt::Key_Control, false);
    }, [&] {
      REQUIRE(f.track.clips.size() == 1);
      CHECK(f.track.clips.begin()->start() == ms(200));
      REQUIRE(far[0]->clips.size() == 1);
      CHECK(near(far[0]->clips.begin()->start(), 187));
    });

    // Side by side: what is under the mouse decides
    const double right = f.a.view->boundingRect().width();
    lower.view->setPos(right, 0.);
    f.step("beside", [&] { f.drag({300, 50}, {right + 400., 50}); }, [&] {
      CHECK(f.track.clips.empty());
      REQUIRE(far[1]->clips.size() == 1);
      CHECK(near(far[1]->clips.begin()->start(), 300));
    });
    lower.view->setPos(50., 300.);
    f.step("past the end", [&] { f.drag({300, 50}, {right + 400., 50}); }, [&] {
      REQUIRE(f.track.clips.size() == 1);
      const auto& view = *static_cast<Track::View*>(f.a.view);
      CHECK(f.track.clips.begin()->start() > ms(1000));
      CHECK(f.track.clips.begin()->start() < view.date(right));
    });

    const auto selectBoth = [&] {
      f.click({300, 50});
      f.hold(Qt::Key_Shift, true);
      f.on = f.b.view;
      f.click({1050, 50});
      f.on = f.a.view;
      f.hold(Qt::Key_Shift, false);
    };
    selectBoth();
    f.step("two, each on its track", [&] { f.drag({300, 50}, {300, 250}); }, [&] {
      CHECK(f.track.clips.empty());
      CHECK(f.other.clips.empty());
      CHECK(far[0]->clips.size() == 1);
      CHECK(far[1]->clips.size() == 1);
    });
    selectBoth();
    const auto before = f.saved();
    const auto index = f.doc.commandStack().currentIndex();
    f.drag({300, 50}, {300, 350});
    CHECK(f.doc.commandStack().currentIndex() == index);
    CHECK(f.saved() == before);
  });
}

TEST_CASE("A clip is not dragged to a track that it holds", "[clips][gui][tracks]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(200, 300);
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
    auto& inner = m.createProcessInNewSlot<Track::Model>(clip.content(), {});
    m.commit();
    TrackLayer layer{inner, f.pctx, &f.root, 200.};

    const auto before = f.saved();
    const auto index = f.doc.commandStack().currentIndex();
    f.drag({300, 50}, {300, 250});
    CHECK(f.doc.commandStack().currentIndex() == index);
    CHECK(f.saved() == before);

    f.hold(Qt::Key_Control, true);
    f.drag({300, 50}, {300, 250});
    f.hold(Qt::Key_Control, false);
    CHECK(inner.clips.size() == 1);
    CHECK(f.track.clips.size() == 1);
  });
}

TEST_CASE("Where clips touch, the side of the mouse decides", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(200, 300);
    auto& b = f.clip(500, 300);
    auto& view = *static_cast<Track::View*>(f.a.view);
    using Track::Part;
    const auto hit = [&](double x, double y) {
      const auto h = view.hit({x, y});
      return std::pair{h.clip, h.part};
    };
    for(TrackClip* selected : {(TrackClip*)nullptr, &a, &b})
    {
      if(selected)
        f.click({selected == &a ? 350. : 650., 50.});
      CHECK(hit(498, 50) == std::pair{&a, Part::End});
      CHECK(hit(502, 50) == std::pair{&b, Part::Start});
      CHECK(hit(493, 17) == std::pair{&a, Part::FadeOut});
      CHECK(hit(507, 17) == std::pair{&b, Part::FadeIn});
    }
    // Over them, it takes the upper half
    auto& c = f.clip(450, 200);
    CHECK(hit(480, 40) == std::pair{&c, Part::Body});
    CHECK(hit(480, 80) == std::pair{&a, Part::Body});
    CHECK(hit(493, 67) == std::pair{&a, Part::FadeOut});
    CHECK(hit(507, 67) == std::pair{&b, Part::FadeIn});
    CHECK(hit(451, 30) == std::pair{&c, Part::Start});
    CHECK(hit(300, 40).first == nullptr);
  });
}

TEST_CASE("The name being typed is kept when the mouse goes elsewhere", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    f.clip(260, 300);
    f.click({210, 80});
    const auto editor = [&] {
      Process::TextEditor* res{};
      for(auto child : f.a.view->childItems())
        if(auto e = dynamic_cast<Process::TextEditor*>(child))
          if(e->isVisible())
            res = e;
      return res;
    };
    const auto pressAt = [&](QPointF pos) {
      QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMousePress};
      ev.setButton(Qt::LeftButton);
      ev.setScenePos(pos);
      QApplication::sendEvent(&f.scene, &ev);
      score::test::spin(50);
    };
    const auto name = c.metadata().getName();

    // Nothing typed: closed as well
    f.key(Qt::Key_F2);
    REQUIRE(editor());
    CHECK(editor()->place().top() == 50.);
    pressAt({1500, 400});
    CHECK(!editor());
    CHECK(c.metadata().getName() == name);

    f.click({210, 80});
    f.key(Qt::Key_F2);
    REQUIRE(editor());
    editor()->line().setText("Chorus");
    pressAt({1500, 150});
    CHECK(!editor());
    CHECK(c.metadata().getName() == "Chorus");

    f.click({210, 80});
    f.key(Qt::Key_F2);
    REQUIRE(editor());
    editor()->line().setText("Bridge");
    QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    f.scene.sendEvent(editor(), &escape);
    score::test::spin(50);
    CHECK(!editor());
    CHECK(c.metadata().getName() == "Chorus");
  });
}

TEST_CASE("Where something falls on a clip says what becomes of it", "[clips][gui][drop]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    const auto sound = dir.filePath("hit.wav");
    score::test::write_ramp_wav(sound, 48000, 9600);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(sound)});
    const auto send = [&](QEvent::Type t, QPointF pos) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(f.a.view->mapToScene(pos));
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      f.scene.sendEvent(f.a.view, &ev);
    };
    const auto drop = [&](QPointF pos) {
      send(QEvent::GraphicsSceneDragEnter, pos);
      send(QEvent::GraphicsSceneDragMove, pos);
      send(QEvent::GraphicsSceneDrop, pos);
    };
    const auto is = [](const TrackClip& clip, double start, double end) {
      CAPTURE(clip.start().msec(), clip.end().msec(), start, end);
      CHECK(near(clip.start(), start));
      CHECK(near(clip.end(), end));
    };

    // Made again when their removal is undone
    const auto ids = std::vector{f.clip(300, 600).id(), f.clip(1000, 400).id()};
    const auto a = [&]() -> TrackClip& { return f.track.clips.at(ids[0]); };
    const auto b = [&]() -> TrackClip& { return f.track.clips.at(ids[1]); };
    const auto made = [&]() -> std::vector<TrackClip*> {
      std::vector<TrackClip*> res;
      for(const auto c : f.track.clipsByDate())
        if(!ossia::contains(ids, c->id()))
          res.push_back(c);
      return res;
    };
    auto& view = *static_cast<Track::View*>(f.a.view);

    f.step("the top of the content: above", [&] { drop({500, 20}); }, [&] {
      REQUIRE(made().size() == 1);
      is(*made()[0], 500, 700);
      is(a(), 300, 900);
      CHECK(view.rect(*made()[0]).bottom() <= view.rect(a()).top());
    });
    f.step("the bottom: below", [&] { drop({500, 95}); }, [&] {
      REQUIRE(made().size() == 1);
      is(*made()[0], 500, 700);
      is(a(), 300, 900);
      CHECK(view.rect(*made()[0]).top() >= view.rect(a()).bottom());
    });
    f.step("the title: instead of it", [&] { drop({500, 5}); }, [&] {
      REQUIRE(f.track.clips.size() == 2);
      REQUIRE(made().size() == 1);
      is(*made()[0], 300, 500);
      is(b(), 1000, 1400);
    });
    f.step("inside: it is cut, and goes on after", [&] { drop({500, 50}); }, [&] {
      REQUIRE(made().size() == 2);
      is(a(), 300, 500);
      is(*made()[0], 500, 700);
      CHECK(score::test::played_by(made()[0]->content()).size() == 1);
      const auto& rest = *made()[1];
      is(rest, 700, 900);
      CHECK(near(rest.clip().settings().contentStart, 400));
      CHECK(view.rect(a()).height() == 100.);
      CHECK(view.rect(*made()[0]).height() == 100.);
    });
    f.step("to the end of it", [&] { drop({800, 50}); }, [&] {
      REQUIRE(made().size() == 1);
      is(a(), 300, 800);
      is(*made()[0], 800, 1000);
    });
    f.step("over the next one too", [&] { drop({880, 50}); }, [&] {
      REQUIRE(made().size() == 1);
      is(a(), 300, 880);
      is(*made()[0], 880, 1080);
      is(b(), 1080, 1400);
      CHECK(near(b().clip().settings().contentStart, 80));
    });
    // Between them, where its end meets the next one
    f.step("in the row", [&] { drop({920, 50}); }, [&] {
      REQUIRE(made().size() == 1);
      is(*made()[0], 920, 1120);
      is(b(), 1120, 1400);
      CHECK(view.rect(b()).height() == 100.);
    });
    for(const bool above : {true, false})
      f.step("a row above or below", [&] { drop({920, above ? 10. : 95.}); }, [&] {
        REQUIRE(made().size() == 1);
        is(*made()[0], 920, 1120);
        is(a(), 300, 900);
        is(b(), 1000, 1400);
        const auto c = view.rect(*made()[0]), next = view.rect(b());
        CHECK((above ? c.bottom() <= next.top() : c.top() >= next.bottom()));
      });
    f.step("beside the clips, nothing changes", [&] { drop({1600, 50}); }, [&] {
      REQUIRE(made().size() == 1);
      is(*made()[0], 1600, 1800);
      is(a(), 300, 900);
    });

    // Among three clips, one above the other
    std::vector<Id<TrackClip>> stack{
        ids[0], f.clip(300, 600).id(), f.clip(300, 600).id()};
    const auto at = [&](int i) -> TrackClip& { return f.track.clips.at(stack[i]); };
    const auto top = [&](const TrackClip& c) { return view.rect(c).top(); };
    std::ranges::sort(stack, std::greater{}, [&](const auto& id) {
      return top(f.track.clips.at(id));
    });
    const auto newest = [&]() -> TrackClip& {
      const auto clips = f.track.clipsByDate();
      return **std::ranges::max_element(
          clips, {}, [](auto* c) { return c->id().val(); });
    };
    const auto body = view.rect(at(1)).adjusted(0., 15., 0., 0.);
    for(const bool above : {true, false})
      f.step("next to the one in the middle", [&] {
        drop({500., above ? body.top() + 1. : body.bottom() - 1.});
      }, [&] {
        REQUIRE(f.track.clips.size() == 5);
        auto& c = newest();
        CHECK(top(at(2)) < top(at(1)));
        CHECK(top(at(1)) < top(at(0)));
        CHECK(top(c) > top(at(above ? 2 : 1)));
        CHECK(top(c) < top(at(above ? 1 : 0)));
      });
    f.step("inside of the one in the middle", [&] { drop({500., body.center().y()}); }, [&] {
      REQUIRE(f.track.clips.size() == 6);
      is(at(1), 300, 500);
      is(at(0), 300, 900);
      is(at(2), 300, 900);
    });
  });
}

TEST_CASE("While something is dragged over a clip, the track shows what it would do", "[clips][gui][drop][paint]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    const auto sound = dir.filePath("hit.wav");
    score::test::write_ramp_wav(sound, 48000, 9600);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(sound)});
    f.clip(300, 600);
    const auto send = [&](QEvent::Type t, QPointF pos) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(f.a.view->mapToScene(pos));
      ev.setMimeData(&mime);
      f.scene.sendEvent(f.a.view, &ev);
    };
    const auto accent = Process::GridStyle::instance().accent.rgb();
    // What has the color of a drop
    const auto shown = [&] {
      const auto img = f.draw();
      QRect res;
      for(int y = 0; y < 100; y++)
        for(int x = 0; x < 2000; x++)
          if(img.pixel(x, y) == accent)
            res |= QRect{x, y, 1, 1};
      return res;
    };
    const auto rest = f.draw();
    CHECK(shown().isNull());
    send(QEvent::GraphicsSceneDragEnter, {500, 50});
    CHECK(near(ms(shown().left()), 500));
    CHECK(shown().height() == 100);

    // Read once the mouse stays there
    score::test::spin(150);
    send(QEvent::GraphicsSceneDragMove, {500, 50});
    CHECK(near(ms(shown().left()), 500));
    CHECK(near(ms(shown().width()), 200));

    // On its title: it goes away, and all of it is surrounded
    send(QEvent::GraphicsSceneDragMove, {500, 5});
    CHECK(near(ms(shown().left()), 300));
    CHECK(near(ms(shown().width()), 600));

    send(QEvent::GraphicsSceneDragMove, {500, 20});
    CHECK(shown().top() == 0);
    CHECK(shown().bottom() < 51);
    // The zones are those of the clip as it is without what is dragged
    send(QEvent::GraphicsSceneDragMove, {500, 21});
    CHECK(shown().bottom() < 51);
    send(QEvent::GraphicsSceneDragMove, {500, 95});
    CHECK(shown().top() > 48);
    CHECK(shown().bottom() == 99);

    // The clips keep their place, and it only depends on the height of the mouse
    auto& view = *static_cast<Track::View*>(f.a.view);
    const auto& there = *f.track.clips.begin();
    const auto was = view.rect(there);
    for(const auto [y, top, bottom] :
        {std::tuple{20, 0, 27}, std::tuple{50, 0, 99}, std::tuple{95, 87, 99}})
      for(double x = 20.; x < 1500.; x += 37.)
      {
        CAPTURE(x, y);
        send(QEvent::GraphicsSceneDragMove, {x, double(y)});
        CHECK(view.rect(there) == was);
        CHECK(shown().top() == top);
        CHECK(std::abs(shown().bottom() - bottom) <= 1);
      }

    send(QEvent::GraphicsSceneDragMove, {1500, 50});
    CHECK(near(ms(shown().left()), 1500));
    send(QEvent::GraphicsSceneDragLeave, {1500, 50});
    CHECK(f.draw() == rest);
  });
}

TEST_CASE("Pasting trims what is below, or moves what follows", "[clips][gui][undo]")
{
  inFixture([](Fixture& f) {
    auto& source = f.clip(f.other, 100, 300);
    f.on = f.b.view;
    f.click({200, 50});
    REQUIRE(f.b.presenter->copy());
    f.on = f.a.view;
    auto& a = f.clip(1000, 400);
    auto& b = f.clip(1400, 400);
    auto& c = f.clip(1850, 100);
    const auto last = a.id().val() > b.id().val() ? a.id() : b.id();
    const auto pasted = [&]() -> const TrackClip& {
      REQUIRE(f.track.clips.size() == 4);
      for(auto& clip : f.track.clips)
        if(clip.id().val() > std::max(last.val(), c.id().val()))
          return clip;
      FAIL("nothing pasted");
      throw;
    };
    const auto choose = [&](double at, const QString& name) {
      Process::LayerContextMenuManager mgr;
      QMenu menu;
      f.a.presenter->fillContextMenu(
          menu, {}, f.a.view->mapToScene(QPointF{at, 50}), mgr);
      const auto actions = menu.actions();
      const auto it = ossia::find_if(
          actions, [&](QAction* act) { return act->text() == name; });
      REQUIRE(it != actions.end());
      (*it)->trigger();
    };
    const auto is = [](const TrackClip& clip, double start, double end) {
      CHECK(clip.start().msec() == start);
      CHECK(clip.end().msec() == end);
    };
    const auto elsewhere = [&] { is(source, 100, 400); };

    f.step("paste, and trim", [&] { choose(1200, "Paste, and trim what is below"); }, [&] {
      is(pasted(), 1200, 1500);
      is(a, 1000, 1200);
      is(b, 1500, 1800);
      CHECK(b.clip().settings().contentStart.msec() == 100.);
      is(c, 1850, 1950);
      elsewhere();
    });
    f.step("paste, and move", [&] { choose(1400, "Paste, and move what follows"); }, [&] {
      is(pasted(), 1400, 1700);
      is(a, 1000, 1400);
      is(b, 1700, 2100);
      is(c, 2150, 2250);
      elsewhere();
    });
    f.step("trim all of a clip", [&] {
      choose(1820, "Paste, and trim what is below");
    }, [&] {
      REQUIRE(f.track.clips.size() == 3);
      is(a, 1000, 1400);
      is(b, 1400, 1800);
      elsewhere();
    });
  });
}

TEST_CASE("The menu of a clip has the words and the keys of the launcher", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    f.clip(200, 300);
    f.click({350, 50});
    Process::LayerContextMenuManager mgr;
    QMenu menu;
    f.a.presenter->fillContextMenu(menu, {}, f.a.view->mapToScene(QPointF{350, 50}), mgr);
    std::vector<std::pair<QString, QKeySequence>> actions;
    for(auto act : menu.actions())
      if(!act->isSeparator())
        actions.emplace_back(act->text(), act->shortcut());
    const auto position = [&](const QString& name, const QKeySequence& key) {
      INFO(name.toStdString());
      const auto it = std::ranges::find(actions, std::pair{name, key});
      REQUIRE(it != actions.end());
      return it - actions.begin();
    };
    const std::ptrdiff_t order[]{
        position("Open", {}),
        position("Rename", Qt::Key_F2),
        position("Color", {}),
        position("Split here", Qt::Key_S),
        position("Mute", Qt::Key_M),
        position("Loop", Qt::Key_L),
        position("At the end of the content", {}),
        position("Duplicate", Qt::CTRL | Qt::Key_D),
        position("Cut", QKeySequence::Cut),
        position("Copy", QKeySequence::Copy),
        position("Paste here", QKeySequence::Paste),
        position("Remove clips", QKeySequence::Delete),
        position("Play from here", {})};
    CHECK(std::ranges::is_sorted(order));
  });
}

TEST_CASE("The name of a track is edited in its header with F2", "[clips][gui]")
{
  inFixture([](Fixture& f) {
    Track::HeaderDelegate header{f.track, f.pctx};
    header.setParentItem(&f.root);
    header.setSize({500., 15.});
    f.step("rename", [&] {
      f.key(Qt::Key_F2);
      f.type(header, "Drums");
    }, [&] { CHECK(f.track.metadata().getName() == "Drums"); });

    header.setParentItem(nullptr);
    f.scene.removeItem(&header);
  });
}

TEST_CASE("The header of a track says what is put in its clips", "[clips][gui][undo]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(100, 600);
    Track::HeaderDelegate header{f.track, f.pctx};
    header.setSize({500., 15.});
    const auto shown = [&] { return header.nameRect().width(); };
    const auto made = [&] {
      Track::HeaderDelegate now{f.track, f.pctx};
      now.setSize({500., 15.});
      return now.nameRect().width();
    };
    const double without = shown();
    CHECK(without == made());

    auto& stack = f.doc.commandStack();
    CommandDispatcher<>{f.ctx.commandStack}
        .submit<Scenario::Command::AddOnlyProcessToInterval>(
            clip.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(),
            QString{}, QPointF{});
    REQUIRE(made() > without);
    CHECK(shown() == made());
    stack.undo();
    CHECK(shown() == without);
    stack.redo();
    CHECK(shown() == made());
    CHECK(shown() > without);
  });
}

TEST_CASE("The loop of a clip is as high as the capitals of its name", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& clip = f.clip(100, 600);
    clip.metadata().setName("HHHH");
    const auto& view = static_cast<const Track::View&>(*f.a.view);
    const auto loop = view.loopRect(clip);
    REQUIRE(!loop.isEmpty());
    for(const double scale : {1., 2.})
    {
      CAPTURE(scale);
      const auto rows = [&](const QRectF& r) {
        QImage img{(r.size() * scale).toSize(), QImage::Format_ARGB32_Premultiplied};
        QPainter p{&img};
        f.scene.render(&p, QRectF{img.rect()}, view.mapRectToScene(r));
        p.end();
        const auto ground = img.pixelColor(0, 0);
        int top = img.height(), bottom = -1;
        for(int y = 0; y < img.height(); y++)
          for(int x = 0; x < img.width(); x++)
            if(std::abs(qGray(img.pixel(x, y)) - qGray(ground.rgb())) > 40)
            {
              top = std::min(top, y);
              bottom = std::max(bottom, y);
            }
        return std::pair{top, bottom};
      };
      const auto sign = rows(loop.adjusted(1., 0., -2., 0.));
      const auto name = rows({loop.right() + 2., loop.y(), 30., loop.height()});
      REQUIRE(name.second >= 0);
      CHECK(sign.second == name.second);
      CHECK(std::abs(sign.first - name.first) <= 1);
    }
  });
}

TEST_CASE("The tape of a track says that it is armed, then that it records", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    Track::HeaderDelegate header{f.track, f.pctx};
    header.setParentItem(&f.root);
    header.setSize({500., 15.});
    const auto& pix = Process::Pixmaps::instance();
    const auto shown = [&] {
      for(auto* c : header.childItems())
        if(auto* arm = dynamic_cast<score::QGraphicsPixmapToggle*>(c);
           arm && arm->toolTip().contains("Record"))
          return arm->pixmap().cacheKey();
      return qint64{};
    };
    CHECK(shown() == pix.record_off.cacheKey());
    f.track.setArmed(true);
    CHECK(shown() == pix.record_on.cacheKey());

    auto& live = Process::LiveTakes::instance();
    Process::LiveTake take{f.track.parent(), Process::LiveTake::Audio, "a"};
    take.recording = true;
    live.add(&take);
    CHECK(shown() == pix.record_on.cacheKey());
    live.remove(&take);

    // In this track, once it is not waiting any more
    take.host = &f.track;
    take.recording = false;
    live.add(&take);
    CHECK(shown() == pix.record_on.cacheKey());
    take.recording = true;
    take.changed();
    // It blinks
    CHECK(score::test::wait_until([&] { return shown() == pix.recording.cacheKey(); }));
    CHECK(score::test::wait_until([&] { return shown() == pix.record_off.cacheKey(); }));
    CHECK(score::test::wait_until([&] { return shown() == pix.recording.cacheKey(); }));
    live.remove(&take);
    CHECK(shown() == pix.record_on.cacheKey());
    f.track.setArmed(false);
    CHECK(shown() == pix.record_off.cacheKey());

    // Not against its inlets
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        f.track.userPorts()->makeAdd(true, Process::PortType::Midi, {}));
    REQUIRE(f.track.inlets().size() == 1);
    double tape = 0., inlet = 0.;
    for(auto* c : header.childItems())
      if(auto* arm = dynamic_cast<score::QGraphicsPixmapToggle*>(c);
         arm && arm->toolTip().contains("Record"))
        tape = c->mapRectToParent(c->boundingRect()).right();
      else if(dynamic_cast<Dataflow::PortItem*>(c))
        inlet = c->mapRectToParent(c->boundingRect()).left();
    CHECK(tape > 0.);
    CHECK(inlet - tape >= Process::headerIconPitch - 3.);
    header.setParentItem(nullptr);
    f.scene.removeItem(&header);
  });
}

TEST_CASE("A track that is dimmed has its clips dimmed", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    f.clip(100, 600);
    const auto bright = [&] {
      const auto img = f.draw();
      return qGray(img.pixel(400, 60));
    };
    const int before = bright();
    REQUIRE(before > 20);
    f.a.view->setOpacity(0.35);
    CHECK(bright() < 0.5 * before);
  });
}

TEST_CASE("A clip whose file is not found says it until the file is back", "[clips][gui][paint][missing]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    const auto path = dir.filePath("half.wav"), away = dir.filePath("away.wav");
    std::vector<float> data(48000, 0.5f);
    drwav_data_format fmt{};
    fmt.container = drwav_container_riff;
    fmt.format = DR_WAVE_FORMAT_IEEE_FLOAT;
    fmt.channels = 1;
    fmt.sampleRate = 48000;
    fmt.bitsPerSample = 32;
    drwav wav;
    REQUIRE(drwav_init_file_write(&wav, path.toStdString().c_str(), &fmt, nullptr));
    drwav_write_pcm_frames(&wav, data.size(), data.data());
    drwav_uninit(&wav);
    REQUIRE(QFile::copy(path, away));

    // From the time a wide one, a narrow one, and what is only a block
    for(auto [start, length] : {std::pair{100, 500}, {700, 30}, {800, 8}})
    {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(path)});
      const auto made = Track::drop(f.track, ms(start), mime);
      REQUIRE(made.size() == 1);
      auto p = made.front()->placement();
      p.settings.length = ms(length);
      EditBuilder edit{f.ctx};
      edit.place(*made.front(), p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::EditClips{edit.finish()});
    }
    const auto red = [&](int from, int to) {
      const auto img = f.draw();
      for(int x = from; x < to; x++)
        for(int y = 0; y < img.height(); y++)
          if(const QColor c = img.pixelColor(x, y);
             c.red() > 120 && c.red() > 2 * c.green() && c.red() > 2 * c.blue())
            return true;
      return false;
    };
    const auto tip = [&](double x) {
      QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverMove};
      ev.setPos({x, 60.});
      f.scene.sendEvent(f.a.view, &ev);
      const auto text = f.a.view->toolTip();
      f.leave();
      return text;
    };
    CHECK(!red(90, 900));
    CHECK(!tip(300.).contains(path));

    std::vector<Media::Sound::ProcessModel*> sounds;
    for(auto& c : f.track.clips)
      for(auto p : score::test::played_by(c.content()))
        sounds.push_back(static_cast<Media::Sound::ProcessModel*>(p));
    REQUIRE(QFile::remove(path));
    for(auto s : sounds)
      s->setFileForced(path);
    CHECK(red(95, 605));
    CHECK(red(695, 735));
    CHECK(red(795, 810));
    for(double x : {300., 715., 804.})
      CHECK(tip(x) == QObject::tr("File not found: %1").arg(path));

    int asked = 0;
    QObject::connect(
        &f.track, &Track::Model::contentsChanged, f.a.view, [&] { asked++; });
    const int index = f.doc.commandStack().currentIndex();
    REQUIRE(QFile::copy(away, path));
    REQUIRE(score::test::spin_until([&] { return !red(90, 900); }));
    CHECK(asked > 0);
    CHECK(f.doc.commandStack().currentIndex() == index);
    CHECK(!tip(300.).contains(path));

    // Another file in its place
    REQUIRE(QFile::remove(path));
    sounds[0]->setFileForced(path);
    CHECK(red(95, 605));
    sounds[0]->setFile(away);
    CHECK(!red(95, 605));
  });
}

TEST_CASE("A clip whose pictures are not found says it until they are back", "[clips][gui][paint][missing]")
{
  const bool movie = GENERATE(true, false);
  inFixture([movie](Fixture& f) {
    QTemporaryDir dir;
    QString path = dir.filePath("picture.png");
    if(movie)
    {
      path = score::test::movie(
          dir.path(), "picture.mov",
          {"-f", "lavfi", "-i", "color=blue:s=64x48:r=25:d=1", "-c:v", "mjpeg"});
      if(path.isEmpty())
        SKIP("no ffmpeg");
    }
    else
    {
      QImage blue{64, 48, QImage::Format_RGB32};
      blue.fill(Qt::blue);
      REQUIRE(blue.save(path));
    }
    const auto away = dir.filePath("away");
    REQUIRE(QFile::copy(path, away));

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    REQUIRE(Track::drop(f.track, ms(100), mime).size() == 1);
    const auto red = [&] {
      const auto img = f.draw();
      for(int x = 95; x < 900; x++)
        for(int y = 0; y < img.height(); y++)
          if(const QColor c = img.pixelColor(x, y);
             c.red() > 120 && c.red() > 2 * c.green() && c.red() > 2 * c.blue())
            return true;
      return false;
    };
    const auto tip = [&] {
      QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverMove};
      ev.setPos({300., 60.});
      f.scene.sendEvent(f.a.view, &ev);
      const auto text = f.a.view->toolTip();
      f.leave();
      return text;
    };
    CHECK(!red());
    CHECK(!tip().contains(path));

    // As in a document that is opened without it
    auto& stack = f.doc.commandStack();
    stack.undo();
    REQUIRE(QFile::remove(path));
    stack.redo();
    CHECK(red());
    CHECK(tip() == QObject::tr("File not found: %1").arg(path));

    const int index = stack.currentIndex();
    REQUIRE(QFile::copy(away, path));
    REQUIRE(score::test::spin_until([&] { return !red(); }));
    CHECK(!tip().contains(path));
    CHECK(stack.currentIndex() == index);
  });
}

TEST_CASE("The gain of a clip is changed by its points", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 400);
    auto& d = f.clip(700, 300);
    const auto s = [&]() -> const ClipSettings& { return c.clip().settings(); };
    const auto other = [&]() -> const ClipSettings& { return d.clip().settings(); };
    const auto place = [&](TrackClip& clip, auto change) {
      EditBuilder edit{f.ctx};
      auto p = clip.placement();
      change(p.settings);
      edit.place(clip, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::FadeClips{edit.finish()});
    };

    // Half of the height is half of the gain
    f.step("volume", [&] { f.drag({400, 17}, {400, 58.5}); }, [&] {
      CHECK(s().gain == Catch::Approx(0.5).margin(0.01));
      CHECK(c.start() == ms(200));
    });
    // 0 dB at most
    f.drag({400, 17}, {400, -60});
    CHECK(s().gain == 1.);

    place(c, [](ClipSettings& s) {
      s.setFadeIn(ms(100));
      s.gain = 0.8;
    });
    // On the line, but not on a point: the clip moves
    const double top = 100. - 83. * 0.8;
    f.step("the line does not take the mouse", [&] { f.drag({330, top}, {400, top}); },
           [&] {
      CHECK(near(c.start(), 270));
      CHECK(s().gain == 0.8);
    });
    const double middle = 100. - 83. * 0.4;
    f.step("bend as an automation", [&] {
      f.hold(Qt::Key_Shift, true);
      f.drag({250, middle}, {250, middle - 15.});
      f.hold(Qt::Key_Shift, false);
    }, [&] {
      CHECK(s().fadeInBend == Catch::Approx(2. * 15. / 83.).margin(0.01));
      CHECK(s().fadeIn == ms(100));
    });
    // The end of the fade, or the slope itself
    for(const QPointF from : {QPointF{300., top}, QPointF{230., 100. - 83. * 0.8 * 0.3}})
      f.step("bend with Shift", [&] {
        f.hold(Qt::Key_Shift, true);
        f.drag(from, from + QPointF{0., 12.});
        f.hold(Qt::Key_Shift, false);
      }, [&] {
        CHECK(s().fadeInBend < 0.);
        CHECK(s().fadeIn == ms(100));
        CHECK(c.start() == ms(200));
      });

    // Every pixel counts, without the steps of the grid
    for(const int by : {3, 7, 13, 21})
      f.step("a fade goes freely", [&] { f.drag({300, top}, {300. + by, top}); }, [&] {
        CHECK(near(s().fadeIn, 100 + by));
      });
    {
      // One over the other: each has its row
      auto& e = f.clip(323, 40);
      const auto from = [&] {
        return *static_cast<Track::View*>(f.a.view)->fadeLine(c, s())->point(FadePoint::In);
      };
      f.step("but catches a clip which is near",
             [&] { f.drag(from(), from() + QPointF{21., 0.}); },
             [&] { CHECK(c.start() + s().fadeIn == e.start()); });
      f.step("only if it is very near",
             [&] { f.drag(from(), from() + QPointF{17., 0.}); },
             [&] { CHECK(near(s().fadeIn, 117)); });
      EditBuilder edit{f.ctx};
      edit.remove(e);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::RemoveClips{edit.finish()});
    }

    // Several of them: as much for each, in one step
    f.click({350, 60});
    f.hold(Qt::Key_Control, true);
    f.click({850, 60});
    f.hold(Qt::Key_Control, false);
    REQUIRE(c.selection.get());
    REQUIRE(d.selection.get());
    f.step("volumes", [&] { f.drag({450, top}, {450, top + 16.6}); }, [&] {
      CHECK(s().gain == Catch::Approx(0.6).margin(0.01));
      CHECK(other().gain == Catch::Approx(0.8).margin(0.01));
    });
    f.step("fades", [&] { f.drag({300, top}, {340, top}); }, [&] {
      CHECK(near(s().fadeIn, 140));
      CHECK(near(other().fadeIn, 40));
    });
    f.click({1500, 60});

    // Their first values
    const auto index = f.doc.commandStack().currentIndex();
    f.doubleClick({450, top});
    CHECK(s().gain == 1.);
    f.doubleClick({300, 17});
    CHECK(s().fadeIn == TimeVal::zero());
    CHECK(f.doc.commandStack().currentIndex() == index + 2);
    CHECK(other().gain == 1.);

    // Lower, only the ends; lower still, none
    const auto part = [&](QPointF pos) {
      return static_cast<Track::View*>(f.a.view)->hit(pos).part;
    };
    CHECK(part({400, 17}) == Track::Part::Volume);
    f.a.presenter->setHeight(40);
    CHECK(part({400, 17}) == Track::Part::Body);
    CHECK(part({207, 17}) == Track::Part::FadeIn);
    f.a.presenter->setHeight(20);
    CHECK(part({207, 10}) == Track::Part::Loop);
    CHECK(part({300, 10}) == Track::Part::Body);
    f.a.presenter->setHeight(100);
    f.clip(1200, 50);
    CHECK(part({1207, 17}) == Track::Part::Body);
  });
}

TEST_CASE("What is not heard of a clip is dark", "[clips][gui][fades][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 400);
    const auto plain = f.draw();
    // Selected or not, a clip at rest has no line
    f.hover({350, 60});
    const auto hovered = f.draw();
    const auto red = score::Skin::instance().Tender1.color();
    CHECK(hovered.pixelColor(400, 17) == red);
    CHECK(hovered.pixelColor(207, 17) == red);
    CHECK(hovered.pixelColor(593, 17) == red);
    // Without anything around it
    CHECK(hovered.pixelColor(450, 16) == red);
    CHECK(hovered.pixelColor(450, 17) == red);
    CHECK(hovered.pixel(450, 18) == hovered.pixel(450, 24));
    f.leave();
    CHECK(f.draw() == plain);

    auto p = c.placement();
    p.settings.setFadeIn(ms(100));
    p.settings.gain = 0.5;
    c.setPlacement(p);
    const auto quiet = f.draw();
    const auto dark = [&](int x, int y) { return quiet.pixel(x, y) != plain.pixel(x, y); };
    CHECK(dark(400, 30));
    CHECK(dark(400, 56));
    CHECK(!dark(400, 61));
    CHECK(dark(230, 80));
    CHECK(!dark(230, 95));
    CHECK(!dark(400, 10));
    // The name is over it
    f.a.presenter->setHeight(20);
    CHECK(f.draw().pixel(400, 5) != f.draw().pixel(400, 17));
  });
}

TEST_CASE("A crossfade is moved, made longer and bent", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(200, 300);
    auto& b = f.clip(400, 300);
    EditBuilder edit{f.ctx};
    crossfade(edit, f.track, {a.id(), b.id()});
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Command::CrossfadeClips{edit.finish()});
    REQUIRE(crossfades(a.placement(), b.placement()));
    const auto& out = a.clip().settings();
    const auto& in = b.clip().settings();

    f.step("its start", [&] { f.drag({400, 17}, {350, 17}); }, [&] {
      CHECK(near(b.start(), 350));
      CHECK(a.end() == ms(500));
      CHECK(b.end() == ms(700));
      CHECK(crossfades(a.placement(), b.placement()));
    });
    f.step("its end", [&] { f.drag({500, 17}, {540, 17}); }, [&] {
      CHECK(near(a.end(), 540));
      CHECK(b.start() == ms(400));
      CHECK(crossfades(a.placement(), b.placement()));
    });
    f.step("all of it", [&] { f.drag({450, 58.5}, {490, 58.5}); }, [&] {
      CHECK(near(b.start(), 440));
      CHECK(a.end() - b.start() == ms(100));
      CHECK(crossfades(a.placement(), b.placement()));
      CHECK(in.fadeInBend == 0.);
    });
    f.step("both bend", [&] { f.drag({450, 58.5}, {450, 40}); }, [&] {
      CHECK(in.fadeInBend > 0.1);
      CHECK(in.fadeInBend == out.fadeOutBend);
      CHECK(b.start() == ms(400));
    });
    f.step("only one", [&] {
      f.hold(Qt::Key_Shift, true);
      f.drag({470, 100. - 83. * 0.7}, {470, 100. - 83. * 0.7 + 15.});
      f.hold(Qt::Key_Shift, false);
    }, [&] {
      CHECK(in.fadeInBend < -0.1);
      CHECK(out.fadeOutBend == 0.);
    });
    // Until one is after the other
    f.step("no crossfade left", [&] { f.drag({400, 17}, {620, 17}); }, [&] {
      CHECK(b.start() == a.end());
      CHECK(in.fadeIn == TimeVal::zero());
      CHECK(out.fadeOut == TimeVal::zero());
    });
  });
}

TEST_CASE("The line of a fade is seen over any picture", "[clips][gui][paint][fades]")
{
  const auto skin = GENERATE(
      ":/skin/DefaultSkin.json", ":/skin/CatppuccinLatteSkin.json");
  const auto tone = GENERATE(Qt::black, Qt::white);
  CAPTURE(skin, int(tone));
  inFixture([&](Fixture& f) {
    const auto load = [](const QString& path) {
      QFile file{path};
      REQUIRE(file.open(QIODevice::ReadOnly));
      score::Skin::instance().load(
          QJsonDocument::fromJson(file.readAll()).object(), score::Skin::Colours);
    };
    load(skin);

    QTemporaryDir dir;
    const auto path = dir.filePath("picture.png");
    QImage picture{1280, 64, QImage::Format_RGB32};
    picture.fill(tone);
    REQUIRE(picture.save(path));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    REQUIRE(Track::drop(f.track, ms(100), mime).size() == 1);
    auto& c = *f.track.clips.begin();
    auto p = c.placement();
    p.settings.length = ms(800);
    p.settings.fadeIn = p.settings.fadeOut = ms(300);
    EditBuilder place{f.ctx};
    place.place(c, p);
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::FadeClips{place.finish()});
    f.click({1500, 50});

    const int picture_tone = qGray(QColor{tone}.rgb());
    REQUIRE(score::test::spin_until(
        [&] { return qGray(f.draw().pixel(500, 60)) == picture_tone; }));
    const auto line = score::Skin::instance().Tender1.color();
    const auto far = [&](QRgb c) {
      return std::abs(qRed(c) - line.red()) + std::abs(qGreen(c) - line.green())
             + std::abs(qBlue(c) - line.blue());
    };
    const auto rest = f.draw();
    f.hover({500, 60});
    const auto img = f.draw();
    f.leave();
    CHECK(f.draw() == rest);
    for(const int x : {200, 270, 320, 680, 730, 800})
    {
      const double gain = (x < 500 ? x - 100 : 900 - x) / 300.;
      const int y = std::lround(100. - gain * 83.);
      CAPTURE(x, y);
      int nearest = 1000, before = 1000;
      for(int i = y - 2; i <= y + 2; i++)
      {
        nearest = std::min(nearest, far(img.pixel(x, i)));
        before = std::min(before, far(rest.pixel(x, i)));
      }
      CHECK(nearest < 200);
      CHECK(before > nearest + 60);
    }
    load(":/skin/DefaultSkin.json");
  });
}

TEST_CASE("Clips draw the sound they play", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    // A second: silent, then loud
    QTemporaryDir dir;
    const auto path = dir.filePath("half.wav");
    std::vector<float> data(48000);
    std::fill(data.begin() + 24000, data.end(), 0.9f);
    drwav_data_format fmt{};
    fmt.container = drwav_container_riff;
    fmt.format = DR_WAVE_FORMAT_IEEE_FLOAT;
    fmt.channels = 1;
    fmt.sampleRate = 48000;
    fmt.bitsPerSample = 32;
    drwav wav;
    REQUIRE(drwav_init_file_write(&wav, path.toStdString().c_str(), &fmt, nullptr));
    drwav_write_pcm_frames(&wav, data.size(), data.data());
    drwav_uninit(&wav);

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    REQUIRE(Track::drop(f.track, ms(100), mime).size() == 1);
    const auto& c = *f.track.clips.begin();

    // Near the top: only what is loud goes there
    const auto loud = [&](const QImage& img, int x) {
      return img.pixel(x, 22) != img.pixel(x, 96);
    };
    REQUIRE(score::test::spin_until([&] { return loud(f.draw(), 900); }));
    auto img = f.draw();
    CHECK(!loud(img, 300));
    CHECK(!loud(img, 550));
    CHECK(loud(img, 650));

    const auto place = [&](auto change) {
      auto p = c.placement();
      change(p.settings);
      EditBuilder edit{f.ctx};
      edit.place(c, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::EditClips{edit.finish()});
      img = f.draw();
    };
    // It follows the window
    place([](ClipSettings& s) { s.contentStart = ms(300); });
    CHECK(!loud(img, 250));
    CHECK(loud(img, 350));
    // And repeats
    place([](ClipSettings& s) {
      s.contentStart = TimeVal::zero();
      s.length = ms(1800);
      s.end = EndMode::Loop;
    });
    CHECK(loud(img, 1000));
    CHECK(!loud(img, 1300));
    CHECK(loud(img, 1700));

    // As when a play head goes over them
    f.clip(400, 300);
    f.clip(500, 600);
    score::test::check_exposed_parts(*f.a.view);
  });
}

TEST_CASE("The overview of a sound has its peaks at any scale", "[media][waveform]")
{
  Media::WaveformSummary s;
  s.bucket = 64;
  s.bucketCount = 1000;
  s.channels = 2;
  s.frames = 64000;
  s.data = std::make_unique<Media::FloatPair[]>(2000);
  s.data[500] = {-0.7f, 0.1f};
  s.data[1000 + 900] = {-0.1f, 0.5f};
  const Media::WaveformOverview o{s};
  CHECK(o.peak(0, 64000) == 0.7f);
  CHECK(o.peak(500 * 64, 500 * 64 + 1) == 0.7f);
  CHECK(o.peak(501 * 64, 502 * 64) == 0.f);
  CHECK(o.peak(40000, 64000) == 0.5f);
  CHECK(o.peak(900 * 64 + 10, 1 << 20) == 0.5f);
  CHECK(o.peak(64000, 65000) == 0.f);
  CHECK(o.peak(-100, 0) == 0.f);
}

TEST_CASE("Clips which overlap are apart, and pass above each other", "[clips][gui][rows]")
{
  inFixture([](Fixture& f) {
    auto& view = *static_cast<Track::View*>(f.a.view);
    using Track::Part;
    const auto under = [&](double x, double y) { return view.hit({x, y}).clip; };
    const auto item = [&](TrackClip& c) { return view.rect(c); };
    auto& a = f.clip(200, 300);
    auto& b = f.clip(400, 300);
    f.clip(1000, 100);
    CHECK(item(a) == QRectF{200, 50, 300, 50});
    CHECK(item(b) == QRectF{400, 0, 300, 50});
    CHECK(view.rect(*f.track.clipsByDate()[2]) == QRectF{1000, 0, 100, 100});

    // What is drawn is what is taken
    for(double y = 0.5; y < 100; y += 7)
      for(double x = 150; x < 1150; x += 9)
      {
        const TrackClip* there{};
        for(auto& c : f.track.clips)
          if(item(c).contains(QPointF{x, y}))
            there = &c;
        if(under(x, y) != there)
          FAIL(x << " " << y);
      }

    f.step("down, below the other", [&] { f.drag({600, 30}, {601, 58}); }, [&] {
      CHECK(b.start() == ms(400));
      CHECK(item(b).top() == 50.);
      CHECK(item(a).top() == 0.);
    });
    f.step("up, above the other", [&] { f.drag({250, 80}, {250, 50}); }, [&] {
      CHECK(item(a).top() == 0.);
      CHECK(item(b).top() == 50.);
    });
    f.step("up and later, at once", [&] { f.drag({250, 80}, {290, 50}); }, [&] {
      CHECK(near(a.start(), 240));
      CHECK(item(a).top() == 0.);
    });
    f.step("less than half a row: it stays", [&] { f.drag({250, 80}, {290, 60}); }, [&] {
      CHECK(near(a.start(), 240));
      CHECK(item(a).top() == 50.);
    });
    f.step("over another one: above", [&] { f.drag({250, 80}, {1050, 80}); }, [&] {
      CHECK(item(a).top() == 0.);
      CHECK(item(a).height() == 50.);
      CHECK(item(b) == QRectF{400, 0, 300, 100});
    });

    // The same row all along
    f.mouse(QEvent::GraphicsSceneMousePress, {250, 80}, {250, 80});
    for(double x = 260; x < 700; x += 10)
    {
      f.mouse(QEvent::GraphicsSceneMouseMove, {x, 80}, {250, 80});
      if(a.end() > b.start() && a.start() < b.end() && item(a).top() != 50.)
        FAIL(x);
    }
    f.key(Qt::Key_Escape);
    f.mouse(QEvent::GraphicsSceneMouseRelease, {700, 80}, {250, 80});
    CHECK(a.start() == ms(200));

    // An area takes what it touches
    f.drag({150, 20}, {450, 40});
    CHECK(b.selection.get());
    CHECK(!a.selection.get());

    f.click({250, 80});
    f.step("duplicate, above what is there", [&] {
      f.key(Qt::Key_D, Qt::ControlModifier);
    }, [&] {
      REQUIRE(f.track.clips.size() == 4);
      const auto copy = f.track.clipsByDate()[2];
      CHECK(copy->start() == ms(500));
      CHECK(item(*copy).top() == 0.);
      CHECK(item(b).top() == 33.);
      CHECK(item(a).top() == 67.);
    });

    f.click({250, 80});
    f.step("extended over: above", [&] {
      auto& c = f.clip(720, 100);
      f.drag({698, 30}, {760, 30});
      CHECK(item(b).top() == 0.);
      CHECK(item(c).top() == 50.);
      f.doc.commandStack().undo();
    }, [] {});

    QTemporaryDir dir;
    const auto one = dir.filePath("one.wav");
    score::test::write_ramp_wav(one, 48000, 4800);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(one)});
    f.step("drop", [&] { REQUIRE(Track::drop(f.track, ms(420), mime).size() == 1); },
           [&] {
      const auto dropped = f.track.clipsByDate()[2];
      CHECK(item(*dropped).top() == 0.);
      CHECK(item(*dropped).height() < 34.);
    });
    // The clip is another one once undone
    f.step("to the other track", [&] { f.drag({250, 80}, {250, 150}); }, [&] {
      CHECK(f.other.clips.size() == 1);
      CHECK(item(b).height() == 100.);
    });
  });
}

TEST_CASE("The clips stay where they are while another one is moved over them", "[clips][gui][rows][gesture]")
{
  inFixture([](Fixture& f) {
    auto& view = *static_cast<Track::View*>(f.a.view);
    using enum QEvent::Type;
    const bool copies = GENERATE(false, true);
    const bool fromOther = GENERATE(false, true);
    CAPTURE(copies, fromOther);
    auto& still = f.clip(1000, 400);
    const auto id = (fromOther ? f.clip(f.other, 100, 200) : f.clip(100, 200)).id();
    const auto c = [&]() -> TrackClip& {
      return (fromOther ? f.other : f.track).clips.at(id);
    };
    if(fromOther)
      f.on = f.b.view;
    const auto was = view.rect(still);
    const auto map = [&](QPointF p) {
      return fromOther ? f.b.view->mapFromItem(f.a.view, p) : p;
    };
    const QPointF from = {150, 50};
    const auto there = [&]() -> TrackClip& {
      TrackClip* res{};
      for(auto& clip : f.track.clips)
        if(&clip != &still && clip.start() > ms(500))
          res = &clip;
      REQUIRE(res);
      return *res;
    };
    for(const auto [y, row] : {std::pair{20., -1}, {50., 0}, {95., 1}})
    {
      INFO(y);
      f.step("move", [&, y = y] {
        if(copies)
          f.hold(Qt::Key_Control, true);
        f.mouse(GraphicsSceneMousePress, from, from);
        for(double x = 200.; x <= 1150.; x += 50.)
        {
          CAPTURE(x);
          f.mouse(GraphicsSceneMouseMove, map({x, y}), from);
          CHECK(view.rect(still) == was);
          if(!copies && !fromOther && x > 250.)
          {
            const auto r = view.rect(c());
            CHECK(r.left() == Catch::Approx(x - 50.).margin(1.));
            CHECK((y < 28. ? r.top() == 0. && r.bottom() == 28.
                   : y < 87. ? r.top() == 0. && r.bottom() == 100.
                             : r.top() == 87. && r.bottom() == 100.));
          }
        }
        f.mouse(GraphicsSceneMouseRelease, map({1150., y}), from);
        if(copies)
          f.hold(Qt::Key_Control, false);
      }, [&, row = row] {
        // What comes from another track is also drawn to the edges of these
        CHECK((near(there().start(), 1100) || fromOther));
        CHECK(still.start() == ms(1000));
        CHECK(still.end() == ms(1400));
        const auto a = view.rect(there()), b = view.rect(still);
        CHECK(a.height() == 50.);
        CHECK(b.height() == 50.);
        // In the row itself, above what it comes over, as always
        CHECK((row <= 0 ? a.top() < b.top() : a.top() > b.top()));
      });
    }
    // Nothing of what is under it is seen through it
    if(!copies && !fromOther)
    {
      const auto drawn = [&](const char* name) {
        still.metadata().setName(name);
        f.mouse(GraphicsSceneMousePress, from, from);
        f.mouse(GraphicsSceneMouseMove, {600., 50.}, from);
        f.mouse(GraphicsSceneMouseMove, {1050., 50.}, from);
        const auto r = view.rect(c()).toRect();
        const auto img = f.draw().copy(r);
        f.key(Qt::Key_Escape);
        f.mouse(GraphicsSceneMouseRelease, {1050., 50.}, from);
        return img;
      };
      CHECK(drawn("Some long name of a clip") == drawn("|"));
    }
    // Abandoned: as before
    f.mouse(GraphicsSceneMousePress, from, from);
    f.mouse(GraphicsSceneMouseMove, map({700, 95}), from);
    f.mouse(GraphicsSceneMouseMove, map({1150, 95}), from);
    f.key(Qt::Key_Escape);
    f.mouse(GraphicsSceneMouseRelease, map({1150, 95}), from);
    CHECK(view.rect(still) == was);
    CHECK(c().start() == ms(100));
  });
}

TEST_CASE("Each of many clips on top of each other can be taken", "[clips][gui][rows]")
{
  inFixture([](Fixture& f) {
    auto& view = *static_cast<Track::View*>(f.a.view);
    std::vector<TrackClip*> clips;
    for(int i = 0; i < 6; i++)
      clips.push_back(&f.clip(200 + i, 300));
    for(const double height : {300., 100., 60., 30.})
    {
      f.a.presenter->setHeight(height);
      f.draw();
      for(auto clip : clips)
      {
        const auto r = view.rect(*clip);
        INFO(height << " " << r.top() << " " << r.height());
        CHECK(view.hit(r.center()).clip == clip);
        CHECK(view.hit({r.right() - 1., r.bottom() - 1.}).part == Track::Part::End);
        CHECK(r.bottom() <= height);
      }
    }
  });
}

TEST_CASE("A crossfade which is cut stays in its row", "[clips][gui][rows]")
{
  inFixture([](Fixture& f) {
    auto& view = *static_cast<Track::View*>(f.a.view);
    using Track::Part;
    // From the bottom to the top, or the reverse
    const bool reversed = GENERATE(false, true);
    auto& a = f.clip(200, 300);
    auto& b = f.clip(400, 300);
    if(reversed)
    {
      auto p = a.placement();
      p.layer = 1;
      EditBuilder edit{f.ctx};
      edit.place(a, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::EditClips{edit.finish()});
    }
    {
      EditBuilder edit{f.ctx};
      crossfade(edit, f.track, {a.id(), b.id()});
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::FadeClips{edit.finish()});
    }
    f.click({1500, 50});
    const auto whole = f.draw();
    const auto cut = [&](TrackClip& c, double at) {
      EditBuilder edit{f.ctx};
      REQUIRE(split(edit, f.track, c.id(), ms(at)));
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SplitClips{edit.finish()});
    };
    const auto [inA, inB] = GENERATE(
        std::pair{450, 0}, std::pair{0, 450}, std::pair{450, 450}, std::pair{420, 470},
        std::pair{470, 420});
    CAPTURE(reversed, inA, inB);
    if(inA)
      cut(a, inA);
    if(inB)
      cut(b, inB);
    REQUIRE(f.track.clips.size() == 2 + (inA > 0) + (inB > 0));

    for(auto& clip : f.track.clips)
    {
      const auto r = view.rect(clip);
      CAPTURE(clip.id().val(), r.left(), r.right());
      CHECK(r.top() == 0.);
      CHECK(r.height() == 100.);
      f.click({1500, 50});
      const auto reached = [&](Part part) -> std::optional<QPointF> {
        for(double x = r.left() + 1.; x < r.right(); x += 1.)
          for(double y : {4., 30., 60., 90.})
            if(const auto h = view.hit({x, y}); h.clip == &clip && h.part == part)
              return QPointF{x, y};
        return std::nullopt;
      };
      const auto at = reached(Part::Body);
      REQUIRE(at);
      f.click(*at);
      CHECK(clip.selection.get());
      CHECK(reached(Part::Start));
      CHECK(reached(Part::End));
    }
    f.click({1500, 50});

    // What is far from the cuts is as before
    const auto after = f.draw();
    int others = 0;
    for(int x = 0; x < 2000; x++)
      if(std::abs(x - inA) > 60 && std::abs(x - inB) > 60)
        for(int y = 0; y < 100; y++)
          others += after.pixel(x, y) != whole.pixel(x, y);
    CHECK(others == 0);
  });
}

TEST_CASE("A crossfade stays in a row, with its handles", "[clips][gui][rows]")
{
  inFixture([](Fixture& f) {
    auto& view = *static_cast<Track::View*>(f.a.view);
    using Track::Part;
    auto& a = f.clip(200, 300);
    auto& b = f.clip(400, 300);
    const auto menu = [&](QMenu& m, QPointF at) {
      f.click(at);
      f.a.presenter->fillContextMenu(
          m, {}, f.a.view->mapToScene(at), Process::LayerContextMenuManager{});
    };
    const auto action = [](QMenu& m, const QString& name) {
      for(auto act : m.actions())
        if(act->text() == name)
          return act;
      FAIL(name.toStdString());
      return (QAction*)nullptr;
    };
    {
      QMenu m;
      menu(m, {600, 30});
      CHECK(!action(m, "Bring forward")->isEnabled());
      CHECK(action(m, "Send backward")->isEnabled());
      CHECK(action(m, "Trim what is below")->isEnabled());
      f.step("backward", [&] { action(m, "Send backward")->trigger(); }, [&] {
        CHECK(view.rect(b).top() == 50.);
      });
      action(m, "Crossfade the overlap")->trigger();
    }
    CHECK(view.rect(a) == QRectF{200, 0, 300, 100});
    CHECK(view.rect(b) == QRectF{400, 0, 300, 100});
    const auto hit = [&](double x, double y) {
      const auto h = view.hit({x, y});
      return std::pair{h.clip, h.part};
    };
    CHECK(hit(402, 60) == std::pair{&b, Part::Start});
    CHECK(hit(498, 60) == std::pair{&a, Part::End});
    CHECK(hit(400, 17) == std::pair{&b, Part::CrossStart});
    CHECK(hit(450, 58) == std::pair{&b, Part::Cross});
    CHECK(hit(500, 17) == std::pair{&b, Part::CrossEnd});
    {
      QMenu m;
      menu(m, {600, 30});
      CHECK(!action(m, "Crossfade the overlap")->isEnabled());
    }
    {
      QMenu m;
      f.clip(1000, 100);
      menu(m, {1050, 30});
      for(auto name : {"Bring forward", "Send backward", "Trim what is below",
                       "Crossfade the overlap"})
        CHECK(!action(m, name)->isEnabled());
    }
  });
}

TEST_CASE("The help of a clip follows what is done to it", "[clips][gui][help]")
{
  inFixture([](Fixture& f) {
    auto& view = *static_cast<Track::View*>(f.a.view);
    auto& a = f.clip(200, 300);
    const auto icon = view.loopRect(a).center();
    QGraphicsSceneHoverEvent over{QEvent::GraphicsSceneHoverMove};
    over.setPos(icon);
    f.scene.sendEvent(&view, &over);
    const auto once = view.toolTip();
    f.click(icon);
    CHECK(a.clip().settings().end == EndMode::Loop);
    const auto loops = view.toolTip();
    CHECK(loops != once);
    f.scene.sendEvent(&view, &over);
    CHECK(view.toolTip() == loops);
    f.doc.commandStack().undo();
    CHECK(view.toolTip() == once);
  });
}

TEST_CASE("A clip is told to loop where the mouse is", "[clips][gui][loop]")
{
  inFixture([](Fixture& f) {
    auto& view = *static_cast<Track::View*>(f.a.view);
    auto& a = f.clip(200, 300);
    auto& b = f.clip(700, 300);
    const auto end = [](TrackClip& c) { return c.clip().settings().end; };
    const auto icon = view.loopRect(a).center();
    CHECK(view.hit(icon).clip == &a);
    CHECK(view.hit(icon).part == Track::Part::Loop);
    // As the buttons of an interval: before the name, which does not move with
    // the mouse, light blue when it is on
    CHECK(view.loopRect(a).right() < 230.);
    const auto name = [&] { return f.draw().copy(230, 0, 60, 12); };
    const auto at_rest = name();
    f.hover({350, 50});
    f.leave();
    CHECK(name() == at_rest);
    // Compare the solid strokes, not antialiased edges or the selection frame.
    const auto strokes = [&](const TrackClip& clip, Process::IconState state) {
      const auto img = f.draw();
      const auto box = view.loopRect(clip).toRect();
      REQUIRE(!box.isEmpty());
      const auto ground = img.pixelColor(box.right() + 1, box.center().y());
      const auto ink = Process::iconColor(state, ground);
      const auto other = Process::iconColor(
          state == Process::IconState::On ? Process::IconState::Off : Process::IconState::On,
          ground);
      CHECK(score::contrast(ink, ground) >= 2.);
      std::vector<QPoint> mask;
      mask.reserve(box.width() * box.height());
      QRect bounds;
      int wrong = 0;
      for(int y = 1; y < box.height(); y++)
        for(int x = 0; x < box.width(); x++)
        {
          const auto pixel = img.pixel(box.topLeft() + QPoint{x, y});
          wrong += pixel == other.rgb();
          if(pixel == ink.rgb())
          {
            mask.emplace_back(x, y);
            bounds |= QRect{x, y, 1, 1};
          }
        }
      CHECK(wrong == 0);
      CHECK(bounds.left() == 2);
      CHECK(bounds.width() == 11);
      CHECK(std::abs(bounds.center().y() - box.height() / 2) <= 1);
      CHECK(bounds.height() >= 4);
      CHECK(mask.size() > 5);
      CHECK(int(mask.size()) < bounds.width() * bounds.height());
      return mask;
    };
    const auto off = strokes(a, Process::IconState::Off);
    f.step("the icon", [&] { f.click(icon); }, [&] {
      const auto on = strokes(a, Process::IconState::On);
      const auto untouched = strokes(b, Process::IconState::Off);
      CHECK(on == off);
      CHECK(untouched == off);
      CHECK(end(a) == EndMode::Loop);
      CHECK(end(b) == EndMode::Stop);
    });
    const auto undone = strokes(a, Process::IconState::Off);
    CHECK(undone == off);
    f.click({350, 50});
    f.step("the key", [&] { f.key(Qt::Key_L); }, [&] {
      CHECK(end(a) == EndMode::Loop);
    });
    f.click({350, 50});
    f.key(Qt::Key_L);
    f.hold(Qt::Key_Shift, true);
    f.click({850, 50});
    f.hold(Qt::Key_Shift, false);
    f.step("those which do not yet", [&] { f.key(Qt::Key_L); }, [&] {
      CHECK(end(a) == EndMode::Loop);
      CHECK(end(b) == EndMode::Loop);
    });
    f.key(Qt::Key_L);
    f.step("and back, all of them", [&] { f.key(Qt::Key_L); }, [&] {
      CHECK(end(a) == EndMode::Stop);
      CHECK(end(b) == EndMode::Stop);
    });
    // A double-click there is two clicks, it does not open the clip
    const auto index = f.doc.commandStack().currentIndex();
    f.doubleClick(icon);
    CHECK(f.doc.commandStack().currentIndex() == index + 2);
    CHECK(end(a) == EndMode::Loop);
  });
}

TEST_CASE("Where the content of a clip ends is seen", "[clips][gui][loop][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    f.clip(1500, 100);
    f.step("trim", [&] { f.drag({499, 50}, {1000, 50}); }, [&] {
      const auto stops = f.draw();
      CHECK(stops.pixel(900, 60) != stops.pixel(400, 60));
      CHECK(stops.pixel(900, 60) == stops.pixel(520, 60));

      EditBuilder edit{f.ctx};
      auto p = c.placement();
      p.settings.end = EndMode::Loop;
      edit.place(c, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SetClipsEnd{edit.finish()});
      const auto loops = f.draw();
      CHECK(loops.pixel(900, 60) == loops.pixel(400, 60));
      // Its line is cut at each pass
      for(int cut : {500, 800})
      {
        CHECK(loops.pixel(cut, 13) != loops.pixel(cut - 10, 13));
        CHECK(loops.pixel(cut, 60) == loops.pixel(cut - 10, 60));
      }
      f.doc.commandStack().undo();
    });
  });
}

TEST_CASE("The part of a clip that loops is drawn at each pass", "[clips][gui][loop][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    const auto set = [&](bool loops) {
      auto p = c.placement();
      p.settings.length = ms(1000);
      p.settings.end = EndMode::Loop;
      p.settings.loopStart = ms(loops ? 100 : 0);
      p.settings.loopLength = ms(loops ? 100 : 0);
      EditBuilder edit{f.ctx};
      edit.place(c, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::SetClipsLoop{edit.finish()});
    };
    set(true);
    const auto empty = f.draw();
    // Its line is cut where the loop starts again
    for(const int x : {400, 500, 1100})
      CHECK(empty.pixel(x, 13) != empty.pixel(x - 10, 13));
    CHECK(empty.pixel(300, 13) == empty.pixel(290, 13));

    Scenario::Command::AddOnlyProcessToInterval cmd{
        c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{}};
    auto& midi = static_cast<Midi::ProcessModel&>(cmd.redo(c.content(), f.ctx));
    const auto add = [&](int id, double start) {
      Midi::NoteData n;
      n.m_start = start / 300.;
      n.m_duration = 30. / 300.;
      n.m_pitch = 64;
      n.m_velocity = 100;
      midi.notes.add(new Midi::Note{Id<Midi::Note>{id}, n, &midi});
    };
    add(1, 20.);
    add(2, 130.);
    add(3, 240.);
    const auto notes = f.draw();
    const auto differs = [&](int x) {
      for(int y = 14; y < 98; y++)
        if(notes.pixel(x, y) != empty.pixel(x, y))
          return true;
      return false;
    };
    CHECK(differs(200 + 35));
    CHECK(differs(200 + 145));
    for(int pass = 1; pass < 9; pass++)
    {
      INFO(pass);
      CHECK(differs(200 + 145 + pass * 100));
      CHECK(!differs(200 + 120 + pass * 100));
      CHECK(!differs(200 + 180 + pass * 100));
    }
  });
}

TEST_CASE("The line of a clip is cut, and filled as it plays", "[clips][gui][paint]")
{
  const QColor ink{200, 100, 50};
  const QColor played{
      Process::Style::instance().IntervalPlayFill().lighter.brush.color().rgb()};
  const QColor ground{Qt::black};
  const auto draw = [&](const TrackLine& line, QRectF seen = {0., 0., 400., 8.}) {
    QImage img{400, 8, QImage::Format_ARGB32_Premultiplied};
    img.fill(ground);
    QPainter p{&img};
    paintTrackLine(p, {100., 2., 200., 2.}, seen, line);
    return img;
  };
  const auto at = [](const QImage& img, int x, int y = 2) { return img.pixelColor(x, y); };

  const auto plain = draw({.color = ink});
  CHECK(at(plain, 99) == ground);
  CHECK(at(plain, 100) == ink);
  CHECK(at(plain, 299, 3) == ink);
  CHECK(at(plain, 300) == ground);
  CHECK(at(plain, 200, 1) == ground);
  CHECK(at(plain, 200, 4) == ground);

  // The content starts 30 before the clip
  const auto loops = draw({.color = ink, .played = 0.5, .origin = 70., .period = 50.});
  for(int cut : {120, 170, 220, 270})
  {
    CHECK(at(loops, cut - 1) == ground);
    CHECK(at(loops, cut) == ground);
    CHECK(at(loops, cut - 2) == (cut < 200 ? played : ink));
    CHECK(at(loops, cut + 1) == (cut < 200 ? played : ink));
  }
  CHECK(at(loops, 100) == played);
  CHECK(at(loops, 199) == played);
  CHECK(at(loops, 200) == ink);

  CHECK(draw({.color = ink, .origin = 100., .period = 3.}) == plain);
  CHECK(draw({.color = ink, .played = -4.}) == plain);
  const auto part = draw({.color = ink, .origin = 100., .period = 50.}, {140., 0., 20., 8.});
  CHECK(at(part, 139) == ground);
  CHECK(at(part, 145) == ink);
  CHECK(at(part, 150) == ground);
  CHECK(at(part, 160) == ground);
}

TEST_CASE("A clip looks like a small interval", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    const auto& skin = score::Skin::instance();
    auto& c = f.clip(200, 300);
    f.clip(500, 300);
    f.clip(1500, 5);
    f.track.metadata().setColor(&score::Skin::Emphasis3);
    const auto color = skin.Emphasis3.color();
    const auto at = [](const QImage& img, int x, int y) { return img.pixelColor(x, y); };

    // The name, the line, then the content
    const auto rest = f.draw();
    CHECK(at(rest, 450, 13) == color);
    CHECK(at(rest, 450, 14) == color);
    // The same tone behind the name and the content, and no frame
    const auto body = at(rest, 450, 60);
    CHECK(body != color);
    for(const auto [x, y] : {std::pair{450, 5}, {450, 0}, {450, 12}, {450, 15}, {200, 60}, {498, 60}, {450, 97}})
    {
      CAPTURE(x, y);
      CHECK(at(rest, x, y) == body);
    }
    // Two clips in a row are apart
    CHECK(at(rest, 499, 60) != body);
    CHECK(at(rest, 499, 13) != color);
    CHECK(at(rest, 500, 60) == body);
    // Without room for more, a block
    CHECK(at(rest, 1502, 13) == color);
    CHECK(at(rest, 1502, 50) != body);
    CHECK(at(rest, 1504, 50) != at(rest, 1502, 50));

    c.selection.set(true);
    const auto selected = f.draw();
    CHECK(at(selected, 300, 13) == skin.Base2.color());
    CHECK(at(selected, 200, 60) == skin.Base2.color());
    CHECK(at(selected, 450, 60) != body);
    CHECK(at(selected, 700, 13) == color);
    c.selection.set(false);

    EditBuilder edit{f.ctx};
    auto placed = c.placement();
    placed.muted = true;
    edit.place(c, placed);
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::TrimClips{edit.finish()});
    const auto muted = f.draw();
    CHECK(at(muted, 300, 13).saturation() < color.saturation() / 2);
    CHECK(at(muted, 700, 13) == color);
    f.doc.commandStack().undo();

    // What has played
    auto& duration = safe_cast<Scenario::IntervalModel*>(f.track.parent())->duration;
    const auto whole = duration.maxDuration().infinite() ? duration.defaultDuration()
                                                         : duration.maxDuration();
    duration.setPlayPercentage(ms(350) / whole);
    const auto playing = f.draw();
    const QColor played{
        Process::Style::instance().IntervalPlayFill().lighter.brush.color().rgb()};
    CAPTURE(
        at(playing, 340, 13).name(QColor::HexArgb).toStdString(),
        played.name(QColor::HexArgb).toStdString(), color.name().toStdString(),
        duration.playPercentage() * whole.msec());
    CHECK(at(playing, 340, 13) == played);
    CHECK(at(playing, 360, 13) == color);
    CHECK(at(playing, 510, 13) == color);
    duration.setPlayPercentage(0.);
    CHECK(f.draw() == rest);
  });
}

TEST_CASE("Each thing that a clip plays has its row", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    const auto empty = f.draw();
    const auto add = [&](double start) {
      Scenario::Command::AddOnlyProcessToInterval cmd{
          c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{}};
      auto& midi = static_cast<Midi::ProcessModel&>(cmd.redo(c.content(), f.ctx));
      for(int pitch : {40, 60})
      {
        Midi::NoteData n;
        n.m_start = start;
        n.m_duration = 0.2;
        n.m_pitch = pitch;
        n.m_velocity = 100;
        midi.notes.add(new Midi::Note{Id<Midi::Note>{pitch}, n, &midi});
      }
    };
    add(0.1);
    add(0.6);
    // Where there is something in a column, under the name
    const auto span = [&](int x, int bottom) {
      const auto img = f.draw();
      int first = -1, last = -1;
      for(int y = 16; y < bottom; y++)
        if(img.pixel(x, y) != empty.pixel(x, y) && img.pixel(x, y) != img.pixel(250, y))
        {
          first = first < 0 ? y : first;
          last = y;
        }
      return std::pair{first, last};
    };
    const auto [a0, a1] = span(400, 98);
    const auto [b0, b1] = span(900, 98);
    REQUIRE(a0 > 0);
    REQUIRE(b0 > 0);
    CHECK(a1 < b0);
    CHECK(b1 > 90);
    // Between them
    const auto img = f.draw();
    CHECK(img.pixel(250, (a1 + b0) / 2) != empty.pixel(250, (a1 + b0) / 2));

    // Too low for two rows: one over the other
    f.a.presenter->setHeight(36);
    const auto [c0, c1] = span(400, 35);
    const auto [d0, d1] = span(900, 35);
    CHECK(c0 > 0);
    CHECK(c0 == d0);
    CHECK(c1 == d1);
  });
}

TEST_CASE("Clips draw what they hold", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    const auto draw = [&] { return f.draw(); };
    const auto empty = draw();
    // A block without anything in it
    CHECK(empty.pixel(700, 50) != empty.pixel(1700, 50));

    Scenario::Command::AddOnlyProcessToInterval cmd{
        c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{}};
    auto& midi = static_cast<Midi::ProcessModel&>(cmd.redo(c.content(), f.ctx));
    const auto painter
        = f.ctx.app.interfaces<Process::ThumbnailPainterList>().find(midi);
    REQUIRE(painter);
    Midi::NoteData n;
    n.m_start = 0.25;
    n.m_duration = 0.5;
    n.m_pitch = 64;
    n.m_velocity = 100;
    midi.notes.add(new Midi::Note{Id<Midi::Note>{1}, n, &midi});

    const auto notes = draw();
    const auto differs = [&](int x) {
      for(int y = 14; y < 98; y++)
        if(notes.pixel(x, y) != empty.pixel(x, y))
          return true;
      return false;
    };
    CHECK(!differs(300));
    CHECK(differs(700));
    CHECK(!differs(1100));
  });
}

TEST_CASE("What a clip holds is the same painted whole or in strips", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    const auto& painters = f.ctx.app.interfaces<Process::ThumbnailPainterList>();
    const auto hold = [&]<typename T>(TrackClip& c, std::type_identity<T>) -> T& {
      Scenario::Command::AddOnlyProcessToInterval cmd{
          c.content(), Metadata<ConcreteKey_k, T>::get(), {}, QPointF{}};
      return static_cast<T&>(cmd.redo(c.content(), f.ctx));
    };
    auto& steps = f.clip(0, 900);
    auto& drums = hold(steps, std::type_identity<Patternist::ProcessModel>{});
    Patternist::Pattern pattern;
    pattern.length = 16;
    pattern.division = 32;
    for(int l = 0; l < 4; l++)
    {
      Patternist::Lane lane{.note = uint8_t(36 + l)};
      for(int i = 0; i < 16; i++)
        lane.pattern.push_back(
            (i * (l + 3)) % 5 < 2 ? Patternist::Note::Note : Patternist::Note::Rest);
      pattern.lanes.push_back(std::move(lane));
    }
    normalize(pattern);
    drums.setPattern(0, pattern);

    auto& tune = f.clip(1000, 1900);
    auto& midi = hold(tune, std::type_identity<Midi::ProcessModel>{});
    for(int i = 0; i < 40; i++)
    {
      Midi::NoteData n;
      n.m_start = i / 40.;
      n.m_duration = 0.013;
      n.m_pitch = 50 + (i * 5) % 17;
      n.m_velocity = 100;
      midi.notes.add(new Midi::Note{Id<Midi::Note>{i + 1}, n, &midi});
    }

    auto& sent = f.clip(2000, 2900);
    auto& messages = hold(sent, std::type_identity<Messages::ProcessModel>{});
    Messages::DatedMessages all;
    for(int i = 0; i < 30; i++)
      all.push_back(
          {ms(i * 29),
           {State::parseAddressAccessor(i % 3 ? "dev:/a" : "dev:/b").value(), float(i)},
           {}});
    messages.apply(Messages::addMessages(messages, all));

    for(const auto* c : {&steps, &tune, &sent})
      for(const double scale : {1., 1.25, 2.})
        for(const double width : {87., 641.3, 1700.})
          for(const double x : {10., 10.4})
          {
            CAPTURE(c == &steps, c == &tune, scale, width, x);
            const QRectF r{x, 5.3, width, 35.};
            const auto zoom = double(c->clip().firstPass(c->clip().settings()).impl) / width;
            const auto paint = [&](QImage& img, const QRect& strip) {
              QPainter p{&img};
              p.setClipRect(strip);
              p.scale(scale, scale);
              const QRectF seen{
                  strip.x() / scale - 1., 0., strip.width() / scale + 2., 60.};
              (void)Clips::paintThumbnail(
                  p, painters, c->clip(), r, seen & r, zoom, QBrush{Qt::white});
            };
            QImage whole{
                int((width + 30.) * scale), int(50 * scale), QImage::Format_ARGB32};
            whole.fill(Qt::black);
            QImage strips = whole;
            paint(whole, whole.rect());
            for(int from = 0, i = 0; from < strips.width(); i++)
            {
              const int w = 7 + (i * 5) % 11;
              paint(strips, QRect{from, 0, w, strips.height()} & strips.rect());
              from += w;
            }
            int lit = 0, others = 0;
            for(int py = 0; py < whole.height(); py++)
              for(int px = 0; px < whole.width(); px++)
              {
                lit += whole.pixel(px, py) != QColor{Qt::black}.rgb();
                others += whole.pixel(px, py) != strips.pixel(px, py);
              }
            CHECK(lit > 0);
            CHECK(others == 0);
          }
  });
}

TEST_CASE("Clips draw the steps of the patterns they play", "[clips][gui][paint][patterns]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(0, 1900);
    const auto empty = f.draw();
    Scenario::Command::AddOnlyProcessToInterval cmd{
        c.content(), Metadata<ConcreteKey_k, Patternist::ProcessModel>::get(), {}, QPointF{}};
    auto& drums = static_cast<Patternist::ProcessModel&>(cmd.redo(c.content(), f.ctx));

    // A sixteenth is 125 ms: a kick on the beats, a hat on the first off-beat, and
    // nothing in the middle one
    const auto lane = [](uint8_t note, std::vector<int> steps) {
      Patternist::Lane l{.note = note};
      l.pattern.resize(16, Patternist::Note::Rest);
      for(int i : steps)
        l.pattern[i] = Patternist::Note::Note;
      return l;
    };
    Patternist::Pattern pattern;
    pattern.length = 16;
    pattern.division = 16;
    pattern.lanes = {lane(36, {0, 4, 8, 12}), lane(38, {}), lane(42, {2})};
    normalize(pattern);
    drums.setPattern(0, pattern);
    REQUIRE(f.ctx.app.interfaces<Process::ThumbnailPainterList>().find(drums));

    // Where there is something in a column
    const auto rows = [&](const QImage& img, int x) {
      std::pair<int, int> res{-1, -1};
      for(int y = 16; y < 98; y++)
        if(img.pixel(x, y) != empty.pixel(x, y))
        {
          res.first = res.first < 0 ? y : res.first;
          res.second = y;
        }
      return res;
    };
    const auto played = f.draw();
    for(int step : {0, 4, 8, 12, 2})
      CHECK(rows(played, step * 125 + 60).first > 0);
    for(int step : {1, 3, 5, 6, 7, 9, 10, 11, 13, 14})
      CHECK(rows(played, step * 125 + 60).first < 0);
    // Apart, the first lane above
    CHECK(rows(played, 60).second < rows(played, 310).first);
    CHECK(rows(played, 60) == rows(played, 560));

    // Drawn again from what is kept, and again once it changes
    CHECK(f.draw() == played);
    pattern.lanes[0].mute = true;
    drums.setPattern(0, pattern);
    const auto muted = f.draw();
    CHECK(rows(muted, 60).first < 0);
    CHECK(rows(muted, 310).first > 0);
    pattern.lanes[0].mute = false;
    pattern.lanes[0].length = 3;
    drums.setPattern(0, pattern);
    const auto shorter = f.draw();
    for(int step : {0, 3, 6, 9, 12})
      CHECK(rows(shorter, step * 125 + 60).first > 0);
    CHECK(rows(shorter, 4 * 125 + 60).first < 0);

    // The process goes away with its clip
    EditBuilder edit{f.ctx};
    edit.remove(c);
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::RemoveClips{edit.finish()});
    f.draw();
    f.doc.commandStack().undo();
    CHECK(f.draw() == shorter);
  });
}

namespace
{
// A graph and an effect sequencer: they are there without any add-on, with an
// audio inlet and outlet.
constexpr auto graph_key = "f5678806-c431-45c5-ae3a-fae5183380fb";
constexpr auto piano_key = "c189e507-3afa-4a53-9369-e38860e6bb2d";
constexpr auto sequencer_key = "9d3e5b1c-7a42-4c0f-8e6b-2f1a6c94d7e5";
constexpr auto rack_key = "7a2b4c36-5a0e-4a8b-9f3e-3a1d9f0c6b55";

struct Nodes
{
  Fixture& f;
  void submit(score::Command* cmd) const
  {
    CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
  }
  Process::ProcessModel&
  add(TrackClip& c, QPointF pos, const char* key = graph_key) const
  {
    auto cmd = new Scenario::Command::AddOnlyProcessToInterval{
        c.content(), UuidKey<Process::ProcessModel>::fromString(QString{key}), {}, pos};
    const auto id = cmd->processId();
    submit(cmd);
    return c.content().processes.at(id);
  }
  Process::ProcessModel& addIn(Process::ProcessModel& host, QPointF pos) const
  {
    auto cmd = new Scenario::Command::AddChildProcess{
        host, UuidKey<Process::ProcessModel>::fromString(QString{graph_key}), {}, pos};
    const auto id = cmd->processId();
    submit(cmd);
    return host.asHost()->childProcesses().at(id);
  }
  score::Command*
  cable(const Process::ProcessModel& from, const Process::ProcessModel& to) const
  {
    auto& model = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(f.doc);
    return new Dataflow::CreateCable{
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
        *from.outlets().front(), *to.inlets().front()};
  }
};

//! The columns of a track where the body of its clips is not as in `empty`
std::vector<int> drawn(const QImage& img, const QImage& empty, int from, int to)
{
  std::vector<int> res;
  for(int x = from; x < to; x++)
    for(int y = 14; y < 98; y++)
      if(img.pixel(x, y) != empty.pixel(x, y))
      {
        res.push_back(x);
        break;
      }
  return res;
}
//! How many separate things are side by side there
int blocks(const std::vector<int>& columns)
{
  int res = columns.empty() ? 0 : 1;
  for(std::size_t i = 1; i < columns.size(); i++)
    res += columns[i] > columns[i - 1] + 1;
  return res;
}
}

TEST_CASE("Clips without a course show their nodes", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    auto& c = f.clip(200, 600);
    const auto empty = f.draw();
    const auto shown = [&] { return drawn(f.draw(), empty, 202, 798); };

    auto& a = nodes.add(c, {0., 0.});
    // Not larger than what can be read, in a clip with a lot of room
    const auto one = shown();
    CHECK(blocks(one) == 1);
    CHECK(one.size() > 20);
    CHECK(one.size() < 80);

    auto& b = nodes.add(c, {400., 0.});
    const auto two = shown();
    REQUIRE(blocks(two) == 2);
    const auto apart = f.draw();

    nodes.submit(nodes.cable(a, b));
    const auto linked = f.draw();
    CHECK(blocks(shown()) == 1);
    // A thin line, and nothing else than before around it
    const int middle = (two.front() + two.back()) / 2;
    int line = 0;
    for(int y = 14; y < 98; y++)
      line += linked.pixel(middle, y) != apart.pixel(middle, y);
    CHECK(line >= 1);
    CHECK(line <= 3);

    // What the cable carries colours the node and the line
    const auto audio = Process::portBrush(Process::PortType::Audio).color();
    const QColor node{linked.pixel(two.front() + 10, 56)};
    CHECK(std::abs(node.hslHue() - audio.hslHue()) < 30);
  });
}

TEST_CASE("The nodes of a clip follow each change", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    auto& c = f.clip(200, 600);
    auto& a = nodes.add(c, {0., 0.});
    auto& b = nodes.add(c, {400., 0.});
    nodes.submit(nodes.cable(a, b));
    auto& model = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(f.doc);
    REQUIRE(model.cables.size() == 1);
    auto& cable = *model.cables.begin();

    bool redrawn{};
    QObject::connect(&f.scene, &QGraphicsScene::changed, &f.scene, [&] { redrawn = true; });
    const auto change = [&](const char* what, score::Command* cmd) {
      INFO(what);
      const auto before = f.draw();
      redrawn = false;
      nodes.submit(cmd);
      const auto after = f.draw();
      CHECK(redrawn);
      CHECK(after != before);
      redrawn = false;
      f.doc.commandStack().undo();
      CHECK(f.draw() == before);
      CHECK(redrawn);
      f.doc.commandStack().redo();
      CHECK(f.draw() == after);
      f.doc.commandStack().undo();
    };
    using namespace Scenario::Command;
    change("move", new Process::MoveNode{b, QPointF{300., 200.}});
    change("resize", new Process::ResizeNode{b, QSizeF{400., 300.}});
    change("fold", new Process::SetNodeFoldMode{b, Process::FoldMode::Folded});
    change("mute", new Process::SetProcessMuted{b, true});
    change("cable off", new Process::SetCableEnabled{cable, false});
    change("remove the cable", new Dataflow::RemoveCable{model, cable});
    change("remove a node", new RemoveProcessFromInterval{c.content(), b.id()});
    change(
        "add a node", new AddOnlyProcessToInterval{
                          c.content(), UuidKey<Process::ProcessModel>::fromString(QString{graph_key}),
                          {}, QPointF{0., 300.}});
  });
}

TEST_CASE("What a clip plays is shown rather than its nodes", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    auto& c = f.clip(200, 600);
    nodes.add(c, {0., 0.}, piano_key);
    const auto alone = f.draw();
    nodes.add(c, {300., 0.});
    CHECK(f.draw() == alone);
  });
}

TEST_CASE("A clip made of a graph shows what is in it", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    auto& c = f.clip(200, 600);
    auto& s = f.clip(1000, 600);
    const auto empty = f.draw();
    auto& graph = nodes.add(c, {0., 0.});
    CHECK(blocks(drawn(f.draw(), empty, 202, 798)) == 1);
    nodes.addIn(graph, {0., 0.});
    auto& second = nodes.addIn(graph, {400., 0.});
    CHECK(blocks(drawn(f.draw(), empty, 202, 798)) == 2);
    const auto before = f.draw();
    nodes.submit(new Process::MoveNode{second, QPointF{600., 100.}});
    CHECK(f.draw() != before);
    // With something next to it, it is a node as the others
    nodes.add(c, {400., 0.});
    CHECK(blocks(drawn(f.draw(), empty, 202, 798)) == 2);

    // The lanes of a sequencer have no place of their own.
    nodes.add(s, {0., 0.}, sequencer_key);
    CHECK(blocks(drawn(f.draw(), empty, 1002, 1598)) == 1);
  });
}

TEST_CASE("A clip made of a sequencer shows its steps", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    auto& c = f.clip(200, 600);
    const auto empty = f.draw();
    auto& s = static_cast<EffectSequencer::Model&>(nodes.add(c, {0., 0.}, sequencer_key));
    std::vector<EffectSequencer::Lane> lanes(2);
    lanes[0].id = 1000;
    lanes[1].id = 1001;
    nodes.submit(new EffectSequencer::EditLanes{s, lanes});
    // Each step apart
    CHECK(blocks(drawn(f.draw(), empty, 202, 798)) == s.pattern().length);

    const auto off = f.draw();
    auto patterns = s.patterns();
    patterns[0].lane(1001).steps[3] = Process::StepState::On;
    nodes.submit(new EffectSequencer::EditPatterns{s, patterns});
    CHECK(blocks(drawn(f.draw(), off, 202, 798)) == 1);
    f.doc.commandStack().undo();
    CHECK(f.draw() == off);

    // With something next to it, it is a node as the others
    nodes.add(c, {900., 0.});
    CHECK(blocks(drawn(f.draw(), empty, 202, 798)) == 2);
  });
}

TEST_CASE("The picture of the steps or the pads of a clip is kept", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    auto& c = f.clip(200, 600);
    int asked = 0;
    ClipGraphs graphs{f.ctx, [&] { asked++; }};
    const QColor ground{40, 60, 60}, ink{120, 200, 200};
    struct How
    {
      QSizeF size{180., 50.};
      double ratio{1.};
      QColor ground;
      double scrolled{};
    };
    const auto paint = [&](How how) {
      QImage img{
          (QSizeF{200., 100.} * how.ratio).toSize(), QImage::Format_ARGB32_Premultiplied};
      img.setDevicePixelRatio(how.ratio);
      img.fill(how.ground);
      QPainter p{&img};
      const QRectF body{QPointF{}, how.size};
      graphs.paint(p, c.clip(), body, body.translated(how.scrolled, 0.), how.ground, ink);
      return img;
    };
    const How usual{.ground = ground};
    const auto made = [&](auto g) {
      const auto before = graphs.drawn();
      g();
      return graphs.drawn() - before;
    };
    // Asks to be painted, once, and is as it was after an undo
    const auto follows = [&](score::Command* cmd) {
      const auto before = paint(usual);
      asked = 0;
      nodes.submit(cmd);
      CHECK(asked == 1);
      CHECK(made([&] { CHECK(paint(usual) != before); }) == 1);
      asked = 0;
      f.doc.commandStack().undo();
      CHECK(asked == 1);
      CHECK(made([&] { CHECK(paint(usual) == before); }) == 1);
      f.doc.commandStack().redo();
      paint(usual);
    };

    SECTION("a sequencer")
    {
      auto& s
          = static_cast<EffectSequencer::Model&>(nodes.add(c, {0., 0.}, sequencer_key));
      std::vector<EffectSequencer::Lane> lanes(2);
      lanes[0].id = 1000;
      lanes[1].id = 1001;
      nodes.submit(new EffectSequencer::EditLanes{s, lanes});

      CHECK(made([&] {
        for(int i = 0; i < 5; i++)
          paint(usual);
        paint({.ground = ground, .scrolled = -20.});
      }) == 1);
      CHECK(made([&] { paint({.size = {90., 50.}, .ground = ground}); }) == 1);
      CHECK(made([&] { paint({.ratio = 2., .ground = ground}); }) == 1);
      CHECK(made([&] { paint({.ground = Qt::darkBlue}); }) == 1);
      paint(usual);
      CHECK(made([&] {
        score::Skin::instance().changed();
        paint(usual);
      }) == 1);

      auto patterns = s.patterns();
      patterns[0].lane(1001).steps[3] = Process::StepState::On;
      follows(new EffectSequencer::EditPatterns{s, patterns});
      lanes[1].bypassed = true;
      follows(new EffectSequencer::EditLanes{s, lanes});
      lanes.emplace_back().id = 1002;
      follows(new EffectSequencer::EditLanes{s, lanes});

      // Next to something else: a node, which is dimmed when it does not play
      auto& other = nodes.add(c, {900., 0.});
      follows(new Process::SetNodeState{other, Process::NodeState::Bypassed});
    }

    SECTION("a rack")
    {
      auto& r = static_cast<NoteRack::Model&>(nodes.add(c, {0., 0.}, rack_key));
      auto& g = nodes.addIn(r, {});
      nodes.addIn(g, {});
      std::vector<NoteRack::Pad> pads(1);
      pads[0].id = 1000;
      pads[0].graph = g.id();
      nodes.submit(new NoteRack::EditPads{r, pads});
      CHECK(made([&] {
        paint(usual);
        paint(usual);
      }) == 1);
      pads[0].note = 41;
      follows(new NoteRack::EditPads{r, pads});
      pads[0].mute = true;
      follows(new NoteRack::EditPads{r, pads});
    }
  });
}

TEST_CASE("The pictures of the steps of many clips are not all kept", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    ClipGraphs graphs{f.ctx, [] {}};
    QImage img{800, 800, QImage::Format_ARGB32_Premultiplied};
    img.setDevicePixelRatio(8.);
    QPainter p{&img};
    std::vector<TrackClip*> clips;
    const auto paint = [&](TrackClip& c) {
      graphs.paint(
          p, c.clip(), {0., 0., 180., 100.}, {0., 0., 180., 100.}, Qt::black, Qt::white);
    };
    for(int i = 0; i < 40; i++)
    {
      auto& c = f.clip(i * 1000, 990);
      clips.push_back(&c);
      auto& s
          = static_cast<EffectSequencer::Model&>(nodes.add(c, {0., 0.}, sequencer_key));
      s.setLanes([] {
        std::vector<EffectSequencer::Lane> lanes(8);
        for(int k = 0; k < 8; k++)
          lanes[k].id = 1000 + k;
        return lanes;
      }());
      paint(c);
      CHECK(graphs.kept() > 0);
      CHECK(graphs.kept() <= ClipGraphs::max_kept);
    }
    CHECK(graphs.drawn() == 40);
    // The last ones are still there
    paint(*clips.back());
    CHECK(graphs.drawn() == 40);
  });
}

TEST_CASE("The nodes of a clip keep their size", "[clips][gui][paint][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    auto& c = f.clip(200, 600);
    const auto drawAt = [&](double msPerPixel) {
      f.a.presenter->on_zoomRatioChanged(ms(msPerPixel).impl);
      return f.draw();
    };
    const auto loop = [&](bool on) {
      auto s = c.clip().settings();
      s.length = ms(on ? 900 : 600);
      s.end = on ? EndMode::Loop : EndMode::Stop;
      c.clip().setSettings(s);
    };
    const auto empty = drawAt(1.), emptyNear = drawAt(0.5);
    loop(true);
    const auto emptyLoop = drawAt(1.);
    loop(false);
    nodes.add(c, {0., 0.});
    nodes.add(c, {400., 0.});

    const auto at = drawn(drawAt(1.), empty, 202, 798);
    CHECK(blocks(at) == 2);
    auto near = drawn(drawAt(0.5), emptyNear, 402, 1598);
    for(int& x : near)
      x -= 200;
    CHECK(near == at);
    loop(true);
    CHECK(drawn(drawAt(1.), emptyLoop, 202, 1098) == at);

    // No room to read anything
    f.a.presenter->setHeight(24.);
    const auto low = f.draw();
    nodes.add(c, {0., 400.});
    CHECK(f.draw() == low);
  });
}

TEST_CASE("The messages of a clip are drawn in it", "[clips][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& track = Fixture::addTrack(*doc);
    const auto& ctx = doc->context();
    EditBuilder edit{ctx};
    const auto id = edit.create(track, ms(0), ms(1000), [&](TrackClip& c) {
      Scenario::Command::AddOnlyProcessToInterval cmd{
          c.content(), Metadata<ConcreteKey_k, Messages::ProcessModel>::get(), {},
          QPointF{}};
      cmd.redo(c.content(), ctx);
    });
    CommandDispatcher<>{ctx.commandStack}.submit(new Command::AddClips{edit.finish()});
    auto& content = track.clips.at(id).content();
    auto& p = safe_cast<Messages::ProcessModel&>(*score::test::played_by(content).front());
    const auto painter
        = app.interfaces<Process::ThumbnailPainterList>().find(p);
    REQUIRE(painter);

    const auto a = State::parseAddressAccessor("dev:/a").value();
    const auto b = State::parseAddressAccessor("dev:/b").value();
    p.apply(Messages::addMessages(
        p, {{ms(100), {a, 1.f}, {}}, {ms(500), {b, 2.f}, {}}, {ms(1000), {b, 3.f}, {}}}));
    const auto draw = [&](TimeVal from, TimeVal to) {
      QImage img{100, 20, QImage::Format_ARGB32};
      img.fill(Qt::black);
      QPainter qp{&img};
      painter->paint(qp, p, QRectF{0., 0., 100., 20.}, from, to, QBrush{Qt::white});
      return img;
    };
    const auto lit = [](const QImage& img, int x, int y) {
      return qRed(img.pixel(x, y)) > 100;
    };
    auto img = draw(ms(0), ms(1000));
    // A row each
    CHECK(lit(img, 10, 5));
    CHECK(!lit(img, 10, 15));
    CHECK(lit(img, 50, 15));
    CHECK(!lit(img, 50, 5));
    CHECK(!lit(img, 30, 5));
    CHECK(lit(img, 99, 15));
    // A part of it, then its loop
    CHECK(lit(draw(ms(400), ms(600)), 50, 15));
    p.setLoops(true);
    p.setLoopDuration(ms(200));
    img = draw(ms(0), ms(1000));
    for(int x : {10, 30, 50, 70, 90})
      CHECK(lit(img, x, 5));
    CHECK(!lit(img, 50, 15));
  });
}

TEST_CASE("A clip is opened full size, and removed while it is shown", "[clips][gui][fullview]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& track = Fixture::addTrack(*doc);
    const auto& ctx = doc->context();
    EditBuilder edit{ctx};
    const auto id = edit.create(track, ms(200), ms(1000), [&](TrackClip& c) {
      Scenario::Command::AddOnlyProcessToInterval cmd{
          c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{}};
      cmd.redo(c.content(), ctx);
    });
    CommandDispatcher<>{ctx.commandStack}.submit(new Command::AddClips{edit.finish()});
    score::test::spin(100);

    auto presenter
        = score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    auto& pres = *presenter;
    pres.setDisplayedInterval(&track.clips.at(id).content());
    score::test::spin(200);
    CHECK(&pres.displayedInterval() == &track.clips.at(id).content());

    // Neither the clip nor what it holds stays selected
    auto& clip = track.clips.at(id);
    doc->selectionStack().pushNewSelection(Selection{&clip});
    doc->selectionStack().pushNewSelection(
        Selection{&*score::test::played_by(clip.content()).front(), &clip.clip().startState()});
    score::test::spin(50);

    doc->commandStack().undo();
    score::test::spin(200);
    CHECK(track.clips.size() == 0);
    const auto alive = [&] {
      const auto s = doc->selectionStack().currentSelection();
      return std::ranges::none_of(s, [](const auto& o) { return o.isNull(); });
    };
    CHECK(alive());
    while(doc->selectionStack().canUnselect())
    {
      doc->selectionStack().unselect();
      CHECK(alive());
    }
    score::test::spin(50);
    CHECK(&pres.displayedInterval() == &score::test::base_interval(*doc));
    doc->commandStack().redo();
    score::test::spin(100);
    CHECK(track.clips.size() == 1);
  });
}

TEST_CASE("Cost of drawing the nodes of many clips", "[.benchmark][clips][gui][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    std::vector<TrackClip*> clips;
    for(int i = 0; i < 200; i++)
      clips.push_back(&f.clip(i * 1000, 990));
    const auto cost = [&](const char* what) {
      // All of them are seen, then a few
      f.a.presenter->setWidth(6000., 6000.);
      for(const double msPerPixel : {35., 10.})
      {
        f.a.presenter->on_zoomRatioChanged(ms(msPerPixel).impl);
        QImage img{6000, 100, QImage::Format_ARGB32_Premultiplied};
        QElapsedTimer t;
        const auto paint = [&] {
          t.start();
          QPainter p{&img};
          f.scene.render(&p, QRectF{0., 0., 6000., 100.}, QRectF{0., 0., 6000., 100.});
          return t.nsecsElapsed() / 1e6;
        };
        const double first = paint();
        double sum = 0.;
        for(int i = 0; i < 50; i++)
          sum += paint();
        std::printf(
            "BENCH %s at %g ms per pixel: first %.2f ms, then %.3f ms\n", what,
            msPerPixel, first, sum / 50.);
      }
    };
    cost("200 empty clips");
    for(auto c : clips)
    {
      std::vector<Process::ProcessModel*> all;
      for(int i = 0; i < 5; i++)
        all.push_back(&nodes.add(*c, {i * 260., (i % 2) * 100.}));
      for(int i = 1; i < 5; i++)
        nodes.submit(nodes.cable(*all[i - 1], *all[i]));
    }
    cost("200 clips of 5 nodes");
  });
}

TEST_CASE("Cost of drawing the lanes and the pads of many clips", "[.benchmark][clips][gui][nodes]")
{
  inFixture([](Fixture& f) {
    const Nodes nodes{f};
    constexpr int count = 100;
    const auto cost = [&](const char* what) {
      f.a.presenter->setWidth(20000., 20000.);
      f.a.presenter->on_zoomRatioChanged(ms(5.).impl);
      QImage img{20000, 100, QImage::Format_ARGB32_Premultiplied};
      QElapsedTimer t;
      const auto paint = [&] {
        t.start();
        QPainter p{&img};
        f.scene.render(&p, QRectF{0., 0., 20000., 100.}, QRectF{0., 0., 20000., 100.});
        return t.nsecsElapsed() / 1e6;
      };
      const double first = paint();
      double sum = 0.;
      for(int i = 0; i < 100; i++)
        sum += paint();
      std::printf("BENCH %s: first %.2f ms, then %.3f ms\n", what, first, sum / 100.);
    };
    std::vector<TrackClip*> clips;
    for(int i = 0; i < count; i++)
      clips.push_back(&f.clip(i * 1000, 990));
    cost("100 empty clips");
    for(auto c : clips)
      nodes.add(*c, {});
    cost("100 clips of one node");
    for(int i = 0; i < count; i++)
      f.doc.commandStack().undo();
    std::vector<EffectSequencer::Model*> sequencers;
    for(auto c : clips)
      sequencers.push_back(
          static_cast<EffectSequencer::Model*>(&nodes.add(*c, {}, sequencer_key)));
    const auto withLanes = [&](int lanes) {
      for(auto s : sequencers)
      {
        std::vector<EffectSequencer::Lane> all(lanes);
        auto patterns = s->patterns();
        for(int i = 0; i < lanes; i++)
        {
          all[i].id = 1000 + i;
          auto& steps = patterns[0].lane(all[i].id).steps;
          for(int k = i % 3; k < std::ssize(steps); k += 2 + i % 3)
            steps[k] = Process::StepState::On;
        }
        s->setLanes(all);
        s->setPatterns(patterns);
      }
    };
    withLanes(1);
    cost("100 sequencers of 1 lane");
    withLanes(4);
    cost("100 sequencers of 4 lanes");
    withLanes(8);
    cost("100 sequencers of 8 lanes");
  });
}

TEST_CASE("Cost of drawing many clips", "[.benchmark][clips][gui]")
{
  inFixture([](Fixture& f) {
    EditBuilder edit{f.ctx};
    for(int i = 0; i < 1000; i++)
      edit.create(f.track, ms(i * 500), ms(1000), [&](TrackClip& c) {
        Scenario::Command::AddOnlyProcessToInterval cmd{
            c.content(), Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {},
            QPointF{}};
        auto& midi = static_cast<Midi::ProcessModel&>(cmd.redo(c.content(), f.ctx));
        for(int n = 0; n < 16; n++)
        {
          Midi::NoteData note;
          note.m_start = n / 16.;
          note.m_duration = 0.05;
          note.m_pitch = 40 + n;
          note.m_velocity = 100;
          midi.notes.add(new Midi::Note{Id<Midi::Note>{n + 1}, note, &midi});
        }
      });
    CommandDispatcher<>{f.ctx.commandStack}.submit(new Command::AddClips{edit.finish()});

    for(const double msPerPixel : {1., 10., 100., 250.})
    {
      f.a.presenter->on_zoomRatioChanged(ms(msPerPixel).impl);
      QImage img{2000, 100, QImage::Format_ARGB32_Premultiplied};
      QElapsedTimer t;
      t.start();
      for(int i = 0; i < 20; i++)
      {
        QPainter p{&img};
        f.scene.render(&p, QRectF{0., 0., 2000., 100.}, QRectF{0., 0., 2000., 100.});
      }
      std::printf(
          "BENCH drawing at %g ms per pixel: %.2f ms\n", msPerPixel,
          t.nsecsElapsed() / 20e6);
    }
  });
}

TEST_CASE("A clip does not move inside of itself", "[clips][gui][tracks]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    f.clip(f.other, 200, 300);
    Track::Model* inside{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
      inside = safe_cast<Track::Model*>(m.createProcessInNewSlot(
          c.content(), Metadata<ConcreteKey_k, Track::Model>::get(), {}));
      m.commit();
    }
    // As when the clip is shown next to its track
    TrackLayer lower{*inside, f.pctx, &f.root, 200.};

    const auto before = f.saved();
    const auto index = f.doc.commandStack().currentIndex();
    f.drag({300, 50}, {337, 250});
    CHECK(f.doc.commandStack().currentIndex() == index);
    CHECK(f.saved() == before);

    // Others do, and a copy of it.
    f.on = f.b.view;
    f.step("another one", [&] { f.drag({300, 50}, {337, 150}); }, [&] {
      CHECK(f.other.clips.empty());
      CHECK(inside->clips.size() == 1);
    });
    f.on = f.a.view;
    f.hold(Qt::Key_Control, true);
    f.drag({300, 50}, {337, 250});
    f.hold(Qt::Key_Control, false);
    REQUIRE(f.track.clips.size() == 1);
    CHECK(inside->clips.size() == 1);
  });
}

TEST_CASE("The arrows go from a clip to the next", "[track][gui][keys]")
{
  inFixture([](Fixture& f) {
    auto& a = f.clip(100, 200);
    auto& b = f.clip(400, 200);
    auto& c = f.clip(700, 200);
    auto& under = f.clip(f.other, 420, 100);
    f.clip(f.other, 1500, 100);
    const auto selected = [&] {
      std::vector<const QObject*> res;
      for(const auto& o : f.ctx.selectionStack.currentSelection())
        res.push_back(o.data());
      return res;
    };
    using List = std::vector<const QObject*>;
    const auto index = f.doc.commandStack().currentIndex();

    f.click({200., 50.});
    REQUIRE(selected() == List{&a});
    f.key(Qt::Key_Right);
    CHECK(selected() == List{&b});
    f.key(Qt::Key_Right);
    CHECK(selected() == List{&c});
    f.key(Qt::Key_Right);
    CHECK(selected() == List{&c});
    f.key(Qt::Key_Left);
    CHECK(selected() == List{&b});

    // To the clip at that time, in the tracks next to it
    f.key(Qt::Key_Up);
    CHECK(selected() == List{&b});
    f.key(Qt::Key_Down);
    CHECK(selected() == List{&under});
    f.key(Qt::Key_Down);
    CHECK(selected() == List{&under});
    f.key(Qt::Key_Up);
    CHECK(selected() == List{&b});

    // From where there is none
    f.click({350., 50.});
    REQUIRE(selected() == List{&f.track});
    f.key(Qt::Key_Right);
    CHECK(selected() == List{&a});
    f.click({350., 50.});
    f.key(Qt::Key_Left);
    CHECK(selected() == List{&c});
    CHECK(f.doc.commandStack().currentIndex() == index);

    QKeyEvent other{QEvent::ShortcutOverride, Qt::Key_Right, Qt::AltModifier};
    other.ignore();
    f.scene.sendEvent(f.on, &other);
    CHECK_FALSE(other.isAccepted());
  });
}

TEST_CASE("What can have inputs and outputs has a place to add the first one", "[clips][nodal][gui]")
{
  inFixture([](Fixture& f) {
    const bool inClip = GENERATE(true, false);
    CAPTURE(inClip);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    const Scenario::IntervalModel& interval
        = inClip ? f.clip(200, 1000).content() : pres.displayedInterval();
    Process::ProcessModel* graph{};
    // As from an older score: a new graph has them
    {
      auto cmd = new Scenario::Command::AddOnlyProcessToInterval{
          interval,
          inClip ? Metadata<ConcreteKey_k, Automation::ProcessModel>::get()
                 : Metadata<ConcreteKey_k, Nodal::Model>::get(),
          {}, {}};
      const auto id = cmd->processId();
      CommandDispatcher<>{f.ctx.commandStack}.submit(cmd);
      graph = const_cast<Process::ProcessModel*>(&interval.processes.at(id));
    }
    REQUIRE(graph);
    if(inClip)
    {
      pres.setDisplayedInterval(&const_cast<Scenario::IntervalModel&>(interval));
      pres.setNodalMode(true);
    }
    else
      pres.setDisplayedProcess(graph);
    score::test::spin(300);
    auto& view = pres.view().view();
    const auto node = [&](bool inputs) {
      return Nodal::portsNode(
          inClip ? interval.processes : static_cast<Nodal::Model&>(*graph).nodes, inputs);
    };
    // From left to right
    const auto places = [&] {
      std::vector<QPointF> res;
      for(auto item : view.scene()->items())
        if(item->isVisible() && item->toolTip() == "Add a port")
          res.push_back(item->mapToScene(item->boundingRect().center()));
      std::ranges::sort(res, {}, [](QPointF p) { return p.x(); });
      return res;
    };
    const auto processes = [&] {
      return inClip ? interval.processes.size()
                    : static_cast<Nodal::Model&>(*graph).nodes.size();
    };
    REQUIRE(places().size() == 2);
    CHECK(!node(true));
    CHECK(!node(false));
    const auto there = processes();
    CHECK(view.visibleRect().contains(places()[0]));
    CHECK(view.visibleRect().contains(places()[1]));

    auto& stack = f.doc.commandStack();
    const auto index = stack.currentIndex();
    score::test::MenuDriver menus;
    menus.answer = [](QMenu& m) { score::test::click(m, "Audio"); };
    for(const bool inputs : {true, false})
    {
      const auto at = places();
      REQUIRE(at.size() == 2);
      score::test::mouseClick(
          *view.viewport(), view.mapFromScene(at[inputs ? 0 : 1]));
      score::test::spin(200);
      REQUIRE(node(inputs));
      CHECK(node(inputs)->metadata().getName() == (inputs ? "Inputs" : "Outputs"));
      CHECK(node(inputs)->inlets().size() + node(inputs)->outlets().size() == 1);
      CHECK(places().size() == 2);
    }
    CHECK(menus.shown == 2);
    CHECK(processes() == there + 2);
    CHECK(stack.currentIndex() == index + 2);
    const auto made = [&] {
      std::vector<std::tuple<QPointF, QString, int>> res;
      for(const bool inputs : {true, false})
        if(const auto n = node(inputs))
          for(const Process::Port* p : [&] {
                std::vector<const Process::Port*> all{n->inlets().begin(), n->inlets().end()};
                all.insert(all.end(), n->outlets().begin(), n->outlets().end());
                return all;
              }())
            res.emplace_back(n->position(), p->name(), p->id().val());
      return res;
    };
    const auto after = made();
    CHECK(after.size() == 2);
    stack.undo();
    stack.undo();
    score::test::spin(100);
    CHECK(processes() == there);
    CHECK(places().size() == 2);
    // Where the second one goes depends on the size of the first one, once shown
    stack.redo();
    score::test::spin(200);
    stack.redo();
    score::test::spin(200);
    CHECK(made() == after);
  });
}

TEST_CASE("What is pasted in another project keeps its sounds", "[clips][gui][files]")
{
  using score::test::TwoProjects;
  inFixture([](Fixture& f) {
    const TwoProjects projects;
    projects.move(f.doc, "a");
    TwoProjects::add(f.doc, f.clip(200, 300).content());
    f.click({350, 50});
    REQUIRE(f.a.presenter->copy());
    f.step("here", [&] { REQUIRE(f.a.presenter->paste()); }, [&] {
      CHECK(
          TwoProjects::files(f.track)
          == QStringList{TwoProjects::sound, TwoProjects::sound});
    });

    auto elsewhere = score::test::new_document(f.pctx.app);
    REQUIRE(elsewhere);
    projects.move(*elsewhere, "b");
    Fixture g{*elsewhere};
    g.step("elsewhere", [&] { REQUIRE(g.a.presenter->paste()); }, [&] {
      CHECK(TwoProjects::files(g.track) == QStringList{projects.file("a")});
    });
  });
}

TEST_CASE("A sound pasted in another project is the same", "[clips][gui][files][paste]")
{
  using score::test::TwoProjects;
  inFixture([](Fixture& f) {
    const TwoProjects projects;
    projects.move(f.doc, "a");
    auto& root = score::test::base_interval(f.doc);
    TwoProjects::add(f.doc, root);
    const auto act = [&]<typename A>(score::Document& doc, std::type_identity<A>) {
      auto& main = score::IDocument::presenterDelegate<
                       Scenario::ScenarioDocumentPresenter>(doc)
                       ->view()
                       .view();
      if(!score::test::showAndActivate(*main.window()))
        SKIP("the window cannot be activated here");
      main.setFocus();
      f.pctx.app.actions.action<A>().action()->trigger();
      score::test::spin(30);
    };
    Selection s;
    for(auto& p : root.processes)
      if(!TwoProjects::files(root).isEmpty() && p.prettyName() == "drums.wav")
        s.append(&p);
    REQUIRE(s.size() == 1);
    f.ctx.selectionStack.pushNewSelection(s);
    act(f.doc, std::type_identity<Actions::CopyContent>{});

    auto elsewhere = score::test::new_document(f.pctx.app);
    REQUIRE(elsewhere);
    projects.move(*elsewhere, "b");
    act(*elsewhere, std::type_identity<Actions::PasteElements>{});
    CHECK(
        TwoProjects::files(score::test::base_interval(*elsewhere))
        == QStringList{projects.file("a")});
  });
}

TEST_CASE("The places of the ports of an empty graph make room for its first node", "[nodal][gui]")
{
  inFixture([](Fixture& f) {
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    // As from an older score: a new graph has the nodes of its ports
    const auto graph = qobject_cast<Nodal::Model*>(score::test::add_process(
        f.doc, QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb"), {}));
    REQUIRE(graph);
    pres.setDisplayedProcess(graph);
    score::test::spin(300);
    auto& scene = *pres.view().view().scene();
    // Where the ports are added, from left to right
    const auto places = [&] {
      std::vector<QRectF> res;
      for(auto item : scene.items())
        if(item->isVisible() && item->toolTip() == "Add a port")
          res.push_back(item->parentItem()->mapRectToParent(
              item->parentItem()->boundingRect()));
      std::ranges::sort(res, {}, [](const QRectF& r) { return r.x(); });
      return res;
    };
    const auto empty = places();
    REQUIRE(empty.size() == 2);

    // Over the outputs
    const auto add = new Scenario::Command::AddChildProcess{
        *graph, Metadata<ConcreteKey_k, EffectSequencer::Model>::get(), {},
        QPointF{250., 10.}};
    const auto id = add->processId();
    CommandDispatcher<>{f.ctx.commandStack}.submit(add);
    const auto child = &graph->nodes.at(id);
    score::test::spin(300);
    const auto clear = [&] {
      const auto now = places();
      REQUIRE(now.size() == 2);
      QRectF node;
      for(auto item : scene.items())
        if(const auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == child)
          node = item->mapRectToParent(item->boundingRect());
      REQUIRE(node.width() > 200.);
      CHECK(now[0].right() < node.left());
      CHECK(now[1].left() > node.right());
    };
    clear();
    child->setPosition({600., 80.});
    clear();
    f.doc.commandStack().undo();
    score::test::spin(100);
    CHECK(places() == empty);
  });
}

TEST_CASE("The nodes of the ports are not under what is added", "[nodal][clips][gui]")
{
  inFixture([](Fixture& f) {
    const bool inClip = GENERATE(true, false);
    CAPTURE(inClip);
    auto& stack = f.doc.commandStack();
    const Scenario::IntervalModel* content{};
    Nodal::Model* graph{};
    if(inClip)
    {
      content = &f.clip(200, 1000).content();
      for(const bool input : {true, false})
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            f.track.userPorts()->makeAdd(input, Process::PortType::Audio, "a"));
    }
    else
    {
      graph = dynamic_cast<Nodal::Model*>(score::test::add_process(
          f.doc,
          score::uuids::toByteArray(Metadata<ConcreteKey_k, Nodal::Model>::get().impl()),
          {}));
      REQUIRE(graph);
      for(const bool input : {true, false})
        CommandDispatcher<>{f.ctx.commandStack}.submit(
            graph->userPorts()->makeAdd(input, Process::PortType::Midi, "a"));
    }
    const auto& processes = inClip ? content->processes : graph->nodes;
    const auto rect = [&](const Process::ProcessModel& p) {
      return Scenario::nodeRect(p, f.ctx).translated(p.position());
    };
    const auto inputs = Nodal::portsNode(processes, true);
    const auto outputs = Nodal::portsNode(processes, false);
    REQUIRE(outputs);
    const auto key = Metadata<ConcreteKey_k, EffectSequencer::Model>::get();
    for(const auto* over : {inputs, outputs})
    {
      if(!over)
        continue;
      // The size of a node is known once it was shown or measured
      score::test::spin(100);
      for(auto& p : processes)
        rect(p);
      const auto before = score::test::save_as_json(f.doc);
      const auto index = stack.currentIndex();
      const auto there = processes.size();
      const QPointF at = over->position() + QPointF{5., 5.};
      if(inClip)
      {
        Scenario::Command::Macro m{
            new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
        REQUIRE(m.createProcessInNewSlot(*content, key, {}, at));
        m.commit();
      }
      else
      {
        REQUIRE(Scenario::addChildProcess(f.ctx, *graph, key, {}, at));
      }
      CHECK(stack.currentIndex() == index + 1);
      REQUIRE(processes.size() == there + 1);
      for(auto& a : processes)
        for(auto& b : processes)
          if(a.id().val() < b.id().val())
            CHECK(!rect(a).intersects(rect(b)));
      stack.undo();
      CHECK((score::test::save_as_json(f.doc) == before));
      stack.redo();
      stack.undo();
      CHECK((score::test::save_as_json(f.doc) == before));
    }
  });
}

TEST_CASE("What is dropped or pasted in a clip that is shown goes in it", "[clips][nodal][gui]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    const auto& content = c.content();
    const auto& interval = *qobject_cast<Scenario::IntervalModel*>(f.track.parent());
    auto& stack = f.doc.commandStack();
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        f.track.userPorts()->makeAdd(false, Process::PortType::Audio, "a"));
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    pres.setDisplayedInterval(&const_cast<Scenario::IntervalModel&>(content));
    pres.setNodalMode(true);
    score::test::spin(300);

    const auto outputs = [&] { return Nodal::portsNode(content.processes, false); };
    REQUIRE(outputs());
    const auto ports = outputs()->inlets().size();

    if(GENERATE(false, true))
    {
      // The other box, whose first port shows it
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          f.track.userPorts()->makeAdd(true, Process::PortType::Audio, "b"));
      score::test::spin(100);
    }
    const auto inputs = [&] { return Nodal::portsNode(content.processes, true); };
    const auto entries = inputs() ? inputs()->outlets().size() : 0;
    const auto inside = content.processes.size(), around = interval.processes.size();
    const auto index = stack.currentIndex();
    SECTION("dropped on the outputs, or the inputs if any")
    {
      const auto box = inputs() ? inputs() : outputs();
      auto& scene = *pres.view().view().scene();
      QPointF at;
      bool found = false;
      for(auto item : scene.items())
        if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == box)
        {
          at = n->mapToScene(n->contentRect().center());
          found = true;
        }
      REQUIRE(found);
      Process::ProcessData data;
      data.key = Metadata<ConcreteKey_k, Nodal::Model>::get();
      QMimeData mime;
      Mime<Process::ProcessData>::Serializer{mime}.serialize(data);
      // The one that a drag of the mouse would find
      QGraphicsItem* on{};
      for(auto item : scene.items(at))
        if(item->isVisible() && item->acceptDrops())
        {
          on = item;
          break;
        }
      REQUIRE(on);
      for(auto type :
          {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDragMove,
           QEvent::GraphicsSceneDrop})
      {
        QGraphicsSceneDragDropEvent ev{type};
        ev.setPos(on->mapFromScene(at));
        ev.setScenePos(at);
        ev.setMimeData(&mime);
        ev.setPossibleActions(Qt::CopyAction);
        ev.setProposedAction(Qt::CopyAction);
        ev.setDropAction(Qt::CopyAction);
        scene.sendEvent(on, &ev);
      }
      score::test::spin(200);
    }
    SECTION("pasted with the clip selected")
    {
      Process::ProcessModel* proc{};
      {
        Scenario::Command::Macro m{
            new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
        proc = m.createProcessInNewSlot(
            content, Metadata<ConcreteKey_k, Nodal::Model>::get(), {});
        m.commit();
      }
      REQUIRE(proc);
      QMimeData mime;
      f.ctx.selectionStack.pushNewSelection({proc});
      score::test::copy(mime, Selection{proc}, f.ctx);
      stack.undo();
      REQUIRE(content.processes.size() == inside);
      f.ctx.selectionStack.pushNewSelection({&c});
      REQUIRE(score::test::paste(mime, f.ctx));
    }

    CHECK(stack.currentIndex() == index + 1);
    CHECK(content.processes.size() == inside + 1);
    CHECK(interval.processes.size() == around);
    REQUIRE(outputs());
    CHECK(outputs()->inlets().size() == ports);
    CHECK((inputs() ? inputs()->outlets().size() : 0) == entries);
    stack.undo();
    CHECK(content.processes.size() == inside);
    pres.setDisplayedInterval(&const_cast<Scenario::IntervalModel&>(interval));
  });
}

TEST_CASE("A clip begins and ends on the same pixels in all that is drawn of it", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    QTemporaryDir dir;
    const auto sound = dir.filePath("hit.wav");
    score::test::write_ramp_wav(sound, 48000, 48000);
    auto& c = f.clip(103.3, 731.7);
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      REQUIRE(m.createProcessInNewSlot(
          c.content(),
          UuidKey<Process::ProcessModel>::fromString(score::test::sound_process_uuid),
          sound));
      m.commit();
    }
    // A short one, with some letters of its name
    auto& d = f.clip(1200.7, 27.3);
    const auto name = [&](TrackClip& clip, const QString& to) {
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Scenario::Command::ChangeElementName<TrackClip>{clip, to});
    };
    name(c, "003_BT0A0D3 and more than what its box can ever have of it");
    name(d, "003_BT0A0D3");
    f.leave();

    for(const double scale : {1., 1.25, 1.5, 2.})
      for(const double zoom : {1., 0.913, 0.377, 1.731, 2.43})
        for(const double at : {0., 0.3, 0.5, 0.77})
          for(const bool selected : {false, true})
          {
            CAPTURE(scale, zoom, at, selected);
            f.root.setPos(at, 0.);
            f.a.presenter->on_zoomRatioChanged(ms(1).impl / zoom);
            f.ctx.selectionStack.pushNewSelection(
                selected ? Selection{&c, &d} : Selection{&f.other});
            QApplication::processEvents();
            QImage img{
                QSize{int(2000 * scale), int(100 * scale)},
                QImage::Format_ARGB32_Premultiplied};
            img.fill(Qt::black);
            {
              QPainter p{&img};
              f.scene.render(
                  &p, QRectF{0., 0., 2000. * scale, 100. * scale},
                  QRectF{0., 0., 2000., 100.});
            }
            for(const auto* clip : {&c, &d})
            {
              const double start = clip->start().msec() * zoom + at;
              const double end = clip->placement().end().msec() * zoom + at;
              if(end > 1990. || end - start < 3.)
                continue;
              const int from = std::max(0, int((start - 4.) * scale));
              const int to = int((end + 4.) * scale);
              // First and last pixel that is painted, in each row
              std::vector<std::pair<int, int>> ends;

              for(int y = int(3 * scale); y < int(96 * scale); y++)
              {
                int first = to, last = from;
                for(int x = from; x < to; x++)
                  if(img.pixel(x, y) != qRgb(0, 0, 0))
                  {
                    first = std::min(first, x);
                    last = x;
                  }
                if(const std::pair end{first, last}; !ossia::contains(ends, end))
                  ends.push_back(end);
              }
              INFO("clip " << start << " " << end);
              for(auto [a, b] : ends)
                UNSCOPED_INFO("from " << a << " to " << b);
              REQUIRE(ends.size() == 1);
              const auto [first, last] = *ends.begin();
              CHECK(std::abs(first - start * scale) <= 0.51);
              // One pixel is left before the next one
              CHECK(std::abs(last + 1. + std::floor(scale) - end * scale) <= 0.51);
              if(selected && (end - start) >= 12.)
              {
                const auto border = img.pixel(first, int(60 * scale));
                CHECK(img.pixel(last, int(60 * scale)) == border);
                CHECK(img.pixel(first, int(30 * scale)) == border);
                CHECK(img.pixel(last, int(30 * scale)) == border);
                CHECK(img.pixel(last - 1, int(60 * scale)) != border);
              }
            }
          }
    f.root.setPos(0., 0.);
  });
}

TEST_CASE("The name of a clip shows its first letters, whatever its width", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(100, 200);
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::ChangeElementName<TrackClip>{c, "MC50"});
    f.leave();
    auto& view = static_cast<Track::View&>(*f.a.view);
    const auto letters = [&] {
      const auto img = f.draw();
      const auto r = view.rect(c);
      const auto light = score::Skin::instance().Light.color();
      int left = 2000, right = 0;
      for(int y = 2; y < 12; y++)
        for(int x = int(r.left()); x < int(r.right()); x++)
          if(qGray(img.pixel(x, y)) > qGray(light.rgb()) / 2)
          {
            left = std::min(left, x);
            right = std::max(right, x);
          }
      return right - left + 1;
    };
    const auto width = [&](double w) {
      EditBuilder edit{f.ctx};
      auto p = c.placement();
      p.settings.length = ms(w);
      edit.place(c, p);
      CommandDispatcher<>{f.ctx.commandStack}.submit(
          new Command::TrimClips{edit.finish()});
    };
    const auto& font = score::Skin::instance().Medium7Pt;
    const double whole = QFontMetricsF{font}.horizontalAdvance("MC50");
    width(200);
    CHECK(!view.loopRect(c).isEmpty());
    // All of it as soon as there is room
    for(double w = whole + 5.; w < 70.; w += 1.)
    {
      CAPTURE(w);
      width(w);
      CHECK(letters() >= whole - 3.);
    }
    for(double w = 14.; w < whole + 5.; w += 1.)
    {
      CAPTURE(w);
      width(w);
      CHECK(letters() >= 4);
    }

    // The sign of the loop leaves the room to a longer one, not to one that has it
    CommandDispatcher<>{f.ctx.commandStack}.submit(
        new Scenario::Command::ChangeElementName<TrackClip>{c, "003_BT0A0D3"});
    width(62);
    CHECK(view.loopRect(c).isEmpty());
    width(140);
    CHECK(!view.loopRect(c).isEmpty());
  });
}

TEST_CASE("Dashes are around the clip that a drop on its title replaces", "[clips][gui][drop][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(100, 200);
    f.leave();
    auto& view = static_cast<Track::View&>(*f.a.view);
    // Of the border that there is: how many times it begins, along the top
    const auto parts = [&](DropMode mode) {
      const auto img = [&] {
        view.setDrop(Track::View::Drop{
            .place = {mode, c.id()}, .start = ms(100), .length = ms(120)});
        return f.draw();
      }();
      const auto accent = Process::GridStyle::instance().accent.rgb();
      int res = 0, last = 0;
      for(int x = 1; x < 400; x++)
        if(img.pixel(x, 0) == accent)
        {
          res += img.pixel(x - 1, 0) != accent;
          last = x;
        }
      return std::pair{res, last};
    };
    const auto [dashes, end] = parts(DropMode::Replace);
    CHECK(dashes > 10);
    // As wide as what goes away, not as what comes
    CHECK(end == 298);
    CHECK(parts(DropMode::Above).first == 1);
    view.setDrop(std::nullopt);
  });
}

TEST_CASE("The state of a clip that is selected shows it when it is opened again", "[clips][gui][select]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    auto& around = pres.displayedInterval();
    const auto dot = [&](const Scenario::StateModel& state) {
      for(auto item : pres.view().scene().items())
        if(auto v = dynamic_cast<Scenario::StateView*>(item))
          if(&v->presenter().model() == &state)
            return v->boundingRect().width();
      FAIL("no state");
      return 0.;
    };
    for(auto* state : {&c.clip().startState(), &c.clip().endState()})
    {
      f.ctx.selectionStack.pushNewSelection({&f.track});
      pres.setDisplayedInterval(&c.content());
      score::test::spin(200);
      const auto rest = dot(*state);
      f.ctx.selectionStack.pushNewSelection(Selection{state});
      QApplication::processEvents();
      const auto selected = dot(*state);
      REQUIRE(selected > rest);
      pres.setDisplayedInterval(&around);
      score::test::spin(100);
      f.ctx.selectionStack.pushNewSelection(Selection{state});
      pres.setDisplayedInterval(&c.content());
      f.ctx.selectionStack.pushNewSelection(Selection{state});
      score::test::spin(200);
      REQUIRE(state->selection.get());
      CHECK(dot(*state) == selected);
      pres.setDisplayedInterval(&around);
      score::test::spin(100);

      // Something else was selected since
      f.ctx.selectionStack.pushNewSelection({&around});
      pres.setDisplayedInterval(&c.content());
      score::test::spin(200);
      CHECK(dot(*state) == rest);
      CHECK_FALSE(state->selection.get());
      pres.setDisplayedInterval(&around);
      score::test::spin(100);
    }
  });
}

TEST_CASE("The fades of a clip are there when it is opened under the mouse", "[clips][gui][fades]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 1000);
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, f.ctx};
      REQUIRE(m.createProcessInNewSlot(
          c.content(),
          UuidKey<Process::ProcessModel>::fromString(score::test::sound_process_uuid), {}));
      m.commit();
    }
    auto s = c.clip().settings();
    s.fadeIn = ms(100);
    c.clip().setSettings(s);
    auto& pres
        = *score::IDocument::presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            f.doc);
    auto& around = pres.displayedInterval();
    auto& viewport = *pres.view().view().viewport();
    viewport.window()->show();
    viewport.window()->raise();
    score::test::spin(200);
    for(const bool over : {true, false})
    {
      CAPTURE(over);
      QCursor::setPos(viewport.mapToGlobal(
          over ? viewport.rect().center() : QPoint{viewport.width() / 2, -40}));
      score::test::spin(50);
      const auto under = QApplication::widgetAt(QCursor::pos());
      UNSCOPED_INFO("cursor " << QCursor::pos().x() << " " << QCursor::pos().y() << " over "
                     << (under ? under->metaObject()->className() : "nothing"));
      REQUIRE((under == &viewport) == over);
      pres.setDisplayedInterval(&c.content());
      f.ctx.selectionStack.deselect();
      score::test::spin(200);
      const auto row = dynamic_cast<ClipRow*>(
          dynamic_cast<Scenario::FullViewIntervalPresenter&>(
              *pres.displayedIntervalPresenter())
              .playedRow());
      REQUIRE(row);
      CHECK(row->overSlots().showsLine() == over);
      pres.setDisplayedInterval(&around);
      score::test::spin(50);
    }
  });
}

TEST_CASE("The name of a clip is typed in the clip itself", "[clips][gui][paint]")
{
  inFixture([](Fixture& f) {
    auto& c = f.clip(200, 300);
    c.metadata().setName("Verse");
    f.clip(700, 100);
    f.click({210, 80});
    const auto draw = [&] {
      QImage img{QSize{1200, 200}, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      f.scene.render(&p, img.rect(), QRectF{0., 0., 600., 100.});
      return img;
    };
    const auto before = draw();
    f.key(Qt::Key_F2);
    Process::TextEditor* editor{};
    for(auto child : f.a.view->childItems())
      if(auto e = dynamic_cast<Process::TextEditor*>(child); e && e->isVisible())
        editor = e;
    REQUIRE(editor);
    CHECK(editor->line().text() == c.metadata().getName());
    CHECK(draw() != before);
    editor->line().deselect();
    editor->line().setReadOnly(true);
    CHECK(draw() == before);
  });
}
