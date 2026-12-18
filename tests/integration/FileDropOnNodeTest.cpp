// A file dragged from outside onto a node of the nodal view, onto one of its
// ports or onto its file control, or onto the process's layer on the
// timeline: the drag shows whether it is taken, the drop sets the process's
// file in one undo step, and a file nothing in the process takes still
// replaces the node, or goes to the scenario under the layer, as before.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Drop.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Media/Sound/SoundModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/widgets/QGraphicsTextButton.hpp>
#include <score/tools/FilePath.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QGraphicsScene>
#include <QImage>
#include <QPointer>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace
{
using score::test::run_events_for;
using score::test::settle;

// avnd's Float value: one value inlet, one value outlet. No file control.
const auto float_key
    = UuidKey<Process::ProcessModel>{"ee3a50c0-a202-4f51-a26d-be57a939997d"};
// Looper (audio, avnd): its "Loop file" is a sound file port.
const auto looper_key
    = UuidKey<Process::ProcessModel>{"a0ad4227-ac3d-448b-a19b-19581ed4e2c6"};
// Image loader (LDR), avnd, threedim: one "Image" file port that takes images.
const auto image_loader_key
    = UuidKey<Process::ProcessModel>{"e6b2c1d8-3f45-4a92-8b17-9c4e0d5a6f3b"};
const auto video_key
    = UuidKey<Process::ProcessModel>{"32dc5341-7748-4c31-a226-82e6bd685744"};
const auto js_key
    = UuidKey<Process::ProcessModel>{"846a5de5-47f9-46c5-a898-013cb20951d0"};

Scenario::IntervalModel& newInterval(score::Document& doc)
{
  auto& scenar = score::test::base_scenario(doc);
  auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
      scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(10000), 0.1, false};
  const auto id = create->createdInterval();
  CommandDispatcher<>{doc.context().commandStack}.submit(create);
  settle();
  return scenar.interval(id);
}

Process::ProcessModel* add(
    score::Document& doc, Scenario::IntervalModel& itv,
    const UuidKey<Process::ProcessModel>& key, const QString& data = {})
{
  if(!doc.context().app.interfaces<Process::ProcessFactoryList>().get(key))
    return nullptr;
  Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, doc.context()};
  auto proc = m.createProcessInNewSlot(itv, key, data, QPointF{100., 100.});
  if(!proc)
    return nullptr;
  // Its ports and controls shown, to drop on them
  m.setProperty<Process::ProcessModel::p_foldMode>(*proc, Process::FoldMode::Unfolded);
  m.commit();
  run_events_for(100);
  return proc;
}

struct Nodal
{
  score::Document* doc{};
  Scenario::IntervalModel* itv{};
  Scenario::ScenarioDocumentPresenter* pr{};
  QTemporaryDir dir;

  explicit Nodal(const score::GUIApplicationContext& app)
  {
    doc = score::test::new_document(app);
    REQUIRE(doc);
    itv = &newInterval(*doc);
    pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    REQUIRE(dir.isValid());
  }

  //! Shows the box's nodes, once its processes are in it
  void show()
  {
    pr->setDisplayedInterval(itv);
    pr->setNodalMode(true);
    run_events_for(200);
  }

  QGraphicsView& view() { return pr->view().view(); }
  QGraphicsScene& scene() { return pr->view().scene(); }
  int undoSteps() const { return doc->commandStack().currentIndex(); }

  Process::NodeItem* node(const Process::ProcessModel& p)
  {
    for(auto item : scene().items())
      if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == &p)
        return n;
    return nullptr;
  }

  //! A point of the node where the node itself takes a drag: not a port, not
  //! a control
  QPointF nodeBody(const Process::ProcessModel& p)
  {
    auto* n = node(p);
    REQUIRE(n);
    const QRectF r = n->sceneBoundingRect();
    for(qreal y = r.top() + 3.; y < r.bottom(); y += 4.)
      for(qreal x = r.left() + 3.; x < r.right(); x += 4.)
        for(auto* item : scene().items(QPointF{x, y}))
          if(item->isEnabled() && item->acceptDrops())
          {
            if(item == n)
              return {x, y};
            break;
          }
    FAIL("no point of the node takes drops itself");
    return {};
  }

  //! A point of the layer of the only process in a box on the timeline where
  //! the layer is what is under the cursor
  QPointF layerBody()
  {
    auto isLayer = [](QGraphicsItem* item) {
      return dynamic_cast<Process::LayerView*>(item) != nullptr;
    };
    for(auto* layer : scene().items())
    {
      // In the scenario of the document, not that scenario itself
      bool inScenario = false;
      for(auto* p = layer->parentItem(); p && !inScenario; p = p->parentItem())
        inScenario = isLayer(p);
      if(!isLayer(layer) || !inScenario)
        continue;
      const QRectF r = layer->sceneBoundingRect();
      for(qreal y = r.top() + 3.; y < r.bottom(); y += 4.)
        for(qreal x = r.left() + 3.; x < r.right(); x += 4.)
          for(auto* under : scene().items(QPointF{x, y}))
            if(under->isEnabled() && under->acceptDrops())
            {
              if(under == layer)
                return {x, y};
              break;
            }
    }
    FAIL("no point of a layer is under the cursor");
    return {};
  }

  QPointF port(const Process::Port& port)
  {
    for(auto item : scene().items())
      if(auto pi = qgraphicsitem_cast<Dataflow::PortItem*>(item); pi && &pi->port() == &port)
        return pi->sceneCenter();
    FAIL("no item for the port");
    return {};
  }

  template <typename Item>
  QPointF control(const Process::ProcessModel& p)
  {
    auto* n = node(p);
    REQUIRE(n);
    for(auto* item : scene().items())
      if(auto c = dynamic_cast<Item*>(item); c && n->isAncestorOf(c))
        return c->sceneBoundingRect().center();
    FAIL("no such control in the node");
    return {};
  }

  QString file(const QString& name)
  {
    const QString path = dir.filePath(name);
    if(name.endsWith(".wav"))
      score::test::write_wav(path, 0.1);
    else
      score::test::write_file(path, "not a known kind of file");
    return path;
  }

  QString relative(const QString& path)
  {
    return score::relativizeFilePath(path, doc->context());
  }
};

Process::FileChooserBase* fileInlet(const Process::ProcessModel& p)
{
  for(auto* in : p.inlets())
    if(auto f = qobject_cast<Process::FileChooserBase*>(in))
      return f;
  return nullptr;
}

std::string valueOf(const Process::ControlInlet& c)
{
  return ossia::convert<std::string>(c.value());
}
}

TEST_CASE("A sound file dropped on a Sound node is its file", "[integration][nodal][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto* snd = qobject_cast<Media::Sound::ProcessModel*>(
        add(*t.doc, *t.itv, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get()));
    REQUIRE(snd);
    t.show();
    QPointer<Media::Sound::ProcessModel> alive = snd;
    const auto processes = t.itv->processes.size();
    const QString wav = t.file("drum.wav");
    const int before = t.undoSteps();

    // A file nothing takes: refused, nothing changes
    CHECK_FALSE(
        score::test::dragFiles(t.view(), t.nodeBody(*snd), {t.file("notes.xyz123")}, true)
            .accepted);
    settle();
    REQUIRE(alive);
    CHECK(snd->userFilePath().isEmpty());
    CHECK(t.undoSteps() == before);

    // Through its File control's command: the process takes it, it is not
    // replaced
    CHECK(score::test::dragFiles(t.view(), t.nodeBody(*snd), {wav}).accepted);
    settle();
    REQUIRE(alive);
    CHECK(t.itv->processes.size() == processes);
    CHECK(snd->userFilePath() == t.relative(wav));
    CHECK(Media::Sound::fileOf(*snd->fileInlet) == t.relative(wav));
    CHECK(t.undoSteps() == before + 1);

    t.doc->commandStack().undo();
    settle();
    CHECK(snd->userFilePath().isEmpty());
    CHECK(t.undoSteps() == before);
  });
}

TEST_CASE(
    "A file dropped on an avnd node, its file port or its file control",
    "[integration][nodal][drop][avnd][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto* loader = add(*t.doc, *t.itv, image_loader_key);
    if(!loader)
      SKIP("The image loader is not in this build");
    auto* port = fileInlet(*loader);
    REQUIRE(port);
    t.show();
    QPointer<Process::ProcessModel> alive = loader;
    const auto processes = t.itv->processes.size();
    const QString png = t.dir.filePath("pixel.png");
    {
      QImage img{2, 2, QImage::Format_RGBA8888};
      img.fill(Qt::red);
      REQUIRE(img.save(png));
    }
    // A file score knows, that the port does not take
    const QString wav = t.file("sound.wav");

    // On the node, a file the port does not take may still replace it, and
    // several files are for the drop handlers, as before
    auto check = [&](QPointF at, bool onControl) {
      const int before = t.undoSteps();
      CHECK_FALSE(
          score::test::dragFiles(t.view(), at, {t.file("x.xyz123")}, true).accepted);
      if(onControl)
      {
        CHECK_FALSE(score::test::dragFiles(t.view(), at, {wav}, true).accepted);
        // Two files for a control that holds one
        CHECK_FALSE(score::test::dragFiles(t.view(), at, {png, png}, true).accepted);
      }
      settle();
      REQUIRE(alive);
      CHECK(valueOf(*port).empty());
      CHECK(t.undoSteps() == before);

      CHECK(score::test::dragFiles(t.view(), at, {png}).accepted);
      settle();
      REQUIRE(alive);
      CHECK(t.itv->processes.size() == processes);
      CHECK(valueOf(*port) == t.relative(png).toStdString());
      CHECK(t.undoSteps() == before + 1);
      t.doc->commandStack().undo();
      settle();
      CHECK(valueOf(*port).empty());
    };

    SECTION("on the node") { check(t.nodeBody(*loader), false); }
    SECTION("on its port") { check(t.port(*port), true); }
    SECTION("on its file control")
    {
      check(t.control<score::QGraphicsTextButton>(*loader), true);
    }
  });
}

TEST_CASE(
    "A file dragged from a file manager onto an avnd node, in the nodal view or a box",
    "[integration][nodal][drop][avnd][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const bool nodal = GENERATE(true, false);
    INFO((nodal ? "the nodal view" : "the nodal slot of its box on the timeline"));
    Nodal t{app};
    auto* loader = add(*t.doc, *t.itv, image_loader_key);
    if(!loader)
      SKIP("The image loader is not in this build");
    auto* port = fileInlet(*loader);
    REQUIRE(port);
    if(nodal)
      t.show();
    QPointer<Process::ProcessModel> alive = loader;
    auto& scenar = score::test::base_scenario(*t.doc);
    const auto boxes = scenar.intervals.size();
    const auto processes = t.itv->processes.size();
    const QString png = t.dir.filePath("pixel.png");
    {
      QImage img{2, 2, QImage::Format_RGBA8888};
      img.fill(Qt::red);
      REQUIRE(img.save(png));
    }
    const QPointF at = t.nodeBody(*loader);
    const int before = t.undoSteps();

    auto takes = [&](const char* manager, auto drag) {
      INFO(manager);
      CHECK(drag().accepted);
      settle();
      REQUIRE(alive);
      CHECK(t.itv->processes.size() == processes);
      CHECK(scenar.intervals.size() == boxes);
      CHECK(valueOf(*port) == t.relative(png).toStdString());
      CHECK(t.undoSteps() == before + 1);
      t.doc->commandStack().undo();
      settle();
      CHECK(valueOf(*port).empty());
    };
    takes("Dolphin", [&] { return score::test::dragFromDolphin(t.view(), at, png); });
    takes("Thunar", [&] {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(png)});
      return score::test::dragMime(
          t.view(), at, mime, false, score::test::fileManagerActions);
    });
  });
}

TEST_CASE(
    "A file dragged from a file manager onto a process's layer on the timeline",
    "[integration][drop][js][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto& ctx = t.doc->context();
    if(!ctx.app.interfaces<Process::ProcessFactoryList>().get(js_key))
      SKIP("The JavaScript process is not in this build");
    // One file control, shown as a layer in its box rather than a node
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    auto* js = m.createProcess(
        *t.itv, js_key,
        QStringLiteral(
            "import Score 1.0\nScript {\n"
            "  AudioFileChooser { objectName: \"a\" }\n"
            "  function onTick(oldtime, time, position, offset) { }\n}\n"),
        QPointF{100., 100.});
    REQUIRE(js);
    m.addLayerInNewSlot(*t.itv, *js);
    m.showRack(*t.itv);
    m.commit();
    run_events_for(200);
    auto* file = fileInlet(*js);
    REQUIRE(file);
    QPointer<Process::ProcessModel> alive = js;
    auto& scenar = score::test::base_scenario(*t.doc);
    const auto boxes = scenar.intervals.size();
    const auto processes = t.itv->processes.size();
    const QPointF at = t.layerBody();
    const QString wav = t.file("take.wav");
    const int before = t.undoSteps();

    // Not a new box with a Sound: the file of the control
    CHECK(score::test::dragFromDolphin(t.view(), at, wav).accepted);
    settle();
    REQUIRE(alive);
    CHECK(t.itv->processes.size() == processes);
    CHECK(scenar.intervals.size() == boxes);
    CHECK(valueOf(*file) == t.relative(wav).toStdString());
    CHECK(t.undoSteps() == before + 1);
    t.doc->commandStack().undo();
    settle();
    CHECK(valueOf(*file).empty());

    // Two files are not for the control: left to the scenario under the layer
    QMimeData two;
    two.setUrls({QUrl::fromLocalFile(wav), QUrl::fromLocalFile(t.file("other.wav"))});
    score::test::dragMime(t.view(), at, two, true, score::test::fileManagerActions);
    settle();
    REQUIRE(alive);
    CHECK(valueOf(*file).empty());
  });
}

TEST_CASE(
    "A file dragged with score's own data is not a file drop, wherever it is dropped",
    "[integration][nodal][drop][avnd][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto* loader = add(*t.doc, *t.itv, image_loader_key);
    if(!loader)
      SKIP("The image loader is not in this build");
    auto* port = fileInlet(*loader);
    REQUIRE(port);
    t.show();
    const QString png = t.dir.filePath("pixel.png");
    {
      QImage img{2, 2, QImage::Format_RGBA8888};
      img.fill(Qt::red);
      REQUIRE(img.save(png));
    }

    // The port, the control and the node judge it alike: the file does not
    // go in the file control
    auto check = [&](QPointF at) {
      const int before = t.undoSteps();
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(png)});
      mime.setData(QStringLiteral("application/x-score-unknown"), QByteArray{"{}"});
      score::test::dragMime(t.view(), at, mime, true);
      settle();
      CHECK(valueOf(*port).empty());
      CHECK(t.undoSteps() == before);
    };

    SECTION("on its port") { check(t.port(*port)); }
    SECTION("on its file control")
    {
      check(t.control<score::QGraphicsTextButton>(*loader));
    }
  });
}

TEST_CASE(
    "A sound file dropped on a node whose sound file port is not shown",
    "[integration][nodal][drop][avnd][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto* looper = add(*t.doc, *t.itv, looper_key);
    if(!looper)
      SKIP("The Looper is not in this build");
    auto* port = fileInlet(*looper);
    REQUIRE(port);
    t.show();
    const int before = t.undoSteps();
    const QString wav = t.file("loop.wav");

    CHECK(score::test::dragFiles(t.view(), t.nodeBody(*looper), {wav}).accepted);
    settle();
    CHECK(valueOf(*port) == t.relative(wav).toStdString());
    CHECK(t.undoSteps() == before + 1);
  });
}

TEST_CASE("A video file dropped on a Video node is its video", "[integration][nodal][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto* video = add(*t.doc, *t.itv, video_key);
    if(!video)
      SKIP("The Video process is not in this build");
    t.show();
    QPointer<Process::ProcessModel> alive = video;
    const auto processes = t.itv->processes.size();
    const int before = t.undoSteps();
    const QString clip = t.file("clip.mp4");

    CHECK(score::test::dragFiles(t.view(), t.nodeBody(*video), {clip}).accepted);
    settle();
    REQUIRE(alive);
    CHECK(t.itv->processes.size() == processes);
    CHECK(video->property("path").toString() == t.relative(clip));
    CHECK(t.undoSteps() == before + 1);

    t.doc->commandStack().undo();
    settle();
    CHECK(video->property("path").toString().isEmpty());
  });
}

TEST_CASE(
    "A file dropped on a node with two file controls goes in the one it is dropped on",
    "[integration][nodal][drop][js][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto* js = add(
        *t.doc, *t.itv, js_key,
        QStringLiteral("import Score 1.0\nScript {\n"
                       "  FileChooser { objectName: \"a\" }\n"
                       "  FileChooser { objectName: \"b\" }\n"
                       "  function onTick(oldtime, time, position, offset) { }\n}\n"));
    if(!js)
      SKIP("The JavaScript process is not in this build");
    std::vector<Process::FileChooserBase*> files;
    for(auto* in : js->inlets())
      if(auto f = qobject_cast<Process::FileChooserBase*>(in))
        files.push_back(f);
    REQUIRE(files.size() == 2);
    t.show();
    QPointer<Process::ProcessModel> alive = js;
    const auto processes = t.itv->processes.size();
    const QString wav = t.file("take.wav");

    // Which one is the user's to say: the node refuses, and does nothing,
    // not even replacing itself with a Sound
    const int before = t.undoSteps();
    CHECK_FALSE(score::test::dragFiles(t.view(), t.nodeBody(*js), {wav}, true).accepted);
    settle();
    REQUIRE(alive);
    CHECK(t.itv->processes.size() == processes);
    CHECK(valueOf(*files[0]).empty());
    CHECK(valueOf(*files[1]).empty());
    CHECK(t.undoSteps() == before);

    // On the second port: that one
    CHECK(score::test::dragFiles(t.view(), t.port(*files[1]), {wav}).accepted);
    settle();
    CHECK(valueOf(*files[0]).empty());
    CHECK(valueOf(*files[1]) == t.relative(wav).toStdString());
    CHECK(t.undoSteps() == before + 1);
  });
}

TEST_CASE(
    "A file dropped on a node that takes no file is replaced by a process made from it",
    "[integration][nodal][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    Nodal t{app};
    auto* fl = add(*t.doc, *t.itv, float_key);
    REQUIRE(fl);
    t.show();
    QPointer<Process::ProcessModel> gone = fl;
    const auto processes = t.itv->processes.size();
    const QString wav = t.file("replace.wav");
    const int before = t.undoSteps();

    // A file no drop handler takes: refused, nothing changes
    CHECK_FALSE(
        score::test::dragFiles(t.view(), t.nodeBody(*fl), {t.file("x.xyz123")}, true)
            .accepted);
    settle();
    REQUIRE(gone);
    CHECK(t.undoSteps() == before);

    CHECK(score::test::dragFiles(t.view(), t.nodeBody(*fl), {wav}).accepted);
    REQUIRE(score::test::wait_until([&] { return gone.isNull(); }));
    REQUIRE(t.itv->processes.size() == processes);
    Media::Sound::ProcessModel* snd{};
    for(auto& p : t.itv->processes)
      if(auto s = qobject_cast<Media::Sound::ProcessModel*>(&p))
        snd = s;
    REQUIRE(snd);
    CHECK(snd->userFilePath() == t.relative(wav));
    CHECK(t.undoSteps() == before + 1);

    t.doc->commandStack().undo();
    settle();
    CHECK(t.itv->processes.size() == processes);
    bool hasFloat = false;
    for(auto& p : t.itv->processes)
      hasFloat |= p.concreteKey() == float_key;
    CHECK(hasFloat);
  });
}

// The extensions of a file control's filters: Qt's "*.wav" patterns, or a
// list of extensions; lower case, each once
TEST_CASE("A file control's filters give its extensions", "[process][drop]")
{
  using L = QStringList;
  CHECK(Process::fileFilterExtensions("Sound files (*.wav *.FLAC);;All (*.*)") == L{"wav", "flac"});
  CHECK(Process::fileFilterExtensions("*.tar.gz *.WAV *.wav") == L{"tar", "wav"});
  CHECK(Process::fileFilterExtensions("(*.mp3)") == L{"mp3"});
  CHECK(Process::fileFilterExtensions("wav flac") == L{"wav", "flac"});
  CHECK(Process::fileFilterExtensions(" .wav, .flac;ogg\t") == L{"wav", "flac", "ogg"});
  CHECK(Process::fileFilterExtensions("WAV wav") == L{"wav"});
  CHECK(Process::fileFilterExtensions("images (png)").isEmpty());
  CHECK(Process::fileFilterExtensions("  ").isEmpty());
  CHECK(Process::fileFilterExtensions("").isEmpty());
}
