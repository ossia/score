// A preset and the files it uses. Those neither beside it nor in the library are
// copied with it or named where they are, as the user answers when it is saved: from
// another project it finds the same files, which a <PROJECT>: path would not.

#include <Effect/EffectLayer.hpp>
#include <Process/ApplicationPlugin.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Preset.hpp>
#include <Process/PresetFiles.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/ProcessState.hpp>
#include <Process/ProjectConsolidation.hpp>

#include <Library/LibraryInterface.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/PresetItemModel.hpp>
#include <Library/PresetSaving.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateStateMacro.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Nodal/Commands.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/MessageBox.hpp>
#include <score/widgets/Notifications.hpp>

#include <ossia/detail/algorithms.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QDirIterator>
#include <QDropEvent>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
const auto looper_uuid = QStringLiteral("a0ad4227-ac3d-448b-a19b-19581ed4e2c6");
const auto recorder_uuid = QStringLiteral("4463dddc-6acf-4106-a680-fed67d8030da");
const auto nodal_uuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");
const auto js_uuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");
const auto pd_uuid = QStringLiteral("7b3b18ea-311b-40f9-b04e-60ec1fe05786");
const auto faust_uuid = QStringLiteral("5354c61a-1649-4f59-b952-5c2f1b79c1bd");
const auto isf_uuid = QStringLiteral("74ca45ff-92c9-44a0-8f1a-754dea05ee1b");
const auto vsa_uuid = QStringLiteral("ea13ed06-d21c-4c84-8d0f-83ce0027b81c");
const auto csf_uuid = QStringLiteral("a5bbffe0-93d2-4e70-995c-cf46c2c43520");
const auto preset_handler_uuid = QStringLiteral("7fc3a366-7792-489f-aca9-79d9f6d4415d");
const auto layer_handler_uuid = QStringLiteral("63767c12-c0cf-4ff2-9da6-d4378e1b2b74");
const auto scenario_handler_uuid = QStringLiteral("9e2d097d-9f0d-4f08-8cf8-bbf1975717db");

using Process::PresetFileMode;

QByteArray contents(const QString& file)
{
  QFile f{file};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return f.readAll();
}

QStringList everything_in(const QString& folder)
{
  QStringList res;
  QDirIterator it{
      folder, QDir::AllEntries | QDir::NoDotAndDotDot, QDirIterator::Subdirectories};
  while(it.hasNext())
    res.push_back(QDir{folder}.relativeFilePath(it.next()));
  res.sort();
  return res;
}

//! A library, two saved projects, and sounds with none of them.
struct Setup
{
  const score::GUIApplicationContext& ctx;
  QTemporaryDir tmp;
  QString root{score::test::canonical(tmp.path())};
  Library::Settings::Model& settings{ctx.settings<Library::Settings::Model>()};
  QString previous{settings.getRootPath()};
  QString kick{root + "/sounds/kick.wav"};
  score::Document* first{};
  Library::PresetItemModel model{ctx, nullptr};
  QString last;
  QObject receiver;

  explicit Setup(const score::GUIApplicationContext& c)
      : ctx{c}
  {
    REQUIRE(tmp.isValid());
    settings.setRootPath(root + "/library");
    settings.setPresetFiles("Ask");
    QSettings{}.remove("Library/LastPresetFiles");
    QDir{}.mkpath(settings.getUserPresetsPath());
    ctx.applicationPlugin<Process::ApplicationPlugin>().clearPresets();
    score::test::write_wav(kick, 0.05);
    first = project("first");

    auto& plugin = ctx.applicationPlugin<Process::ApplicationPlugin>();
    const auto changed = [this](int row) { last = presets()[row].path; };
    QObject::connect(
        &plugin, &Process::ApplicationPlugin::presetAdded, &receiver, changed);
    QObject::connect(
        &plugin, &Process::ApplicationPlugin::presetChanged, &receiver, changed);
  }
  ~Setup()
  {
    settings.setPresetFiles("Ask");
    settings.setRootPath(previous);
  }

  score::Document* project(const QString& name) const
  {
    REQUIRE(QDir{}.mkpath(root + "/" + name));
    return score::test::project_document(ctx, root + "/" + name);
  }

  //! With its file, as the document stores it
  static Process::ProcessModel* looper(score::Document& doc, const QString& file)
  {
    auto* proc = score::test::add_process(doc, looper_uuid, {});
    REQUIRE(proc);
    auto* control = score::test::file_control(*proc);
    REQUIRE(control);
    control->setValue(
        file.isEmpty() ? std::string{}
                       : score::relativizeFilePath(file, doc.context()).toStdString());
    return proc;
  }

  const std::vector<Process::Preset>& presets() const
  {
    return ctx.applicationPlugin<Process::ApplicationPlugin>().presets;
  }
  //! The last one added or changed
  const Process::Preset& saved() const
  {
    REQUIRE(!presets().empty());
    const auto it = ossia::find_if(presets(), [&](auto& p) { return p.path == last; });
    REQUIRE(it != presets().end());
    return *it;
  }
  Process::Preset read(const QString& file) const
  {
    auto p = Process::Preset::fromFile(
        ctx.interfaces<Process::ProcessFactoryList>(), file);
    REQUIRE(p);
    return *p;
  }

  //! The file a process finds once a preset is loaded in it, in this document
  static QString found(score::Document& doc, const Process::Preset& p)
  {
    auto* proc = looper(doc, {});
    REQUIRE(Process::loadPreset(*proc, p, doc.context()));
    return score::locateFilePath(
        score::test::control_string(*score::test::file_control(*proc)), doc.context());
  }
};

//! Answers the question about the files of a preset
struct Answer
{
  QString button;
  bool always{};
  int asked{};
  QString text;
  QString byDefault;
  QTimer timer;

  explicit Answer(QString b, bool a = false)
      : button{std::move(b)}
      , always{a}
  {
    timer.setInterval(20);
    QObject::connect(&timer, &QTimer::timeout, [this] {
      auto* const box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
      if(!box)
        return;
      // Whether to replace a snippet
      if(!box->checkBox())
      {
        box->button(QMessageBox::Yes)->click();
        return;
      }
      asked++;
      text = box->text();
      byDefault = box->defaultButton()->objectName();
      box->checkBox()->setChecked(always);
      if(auto* b = box->findChild<QPushButton*>(button); b && !button.isEmpty())
        b->click();
      else
        box->reject();
    });
    timer.start();
  }
};

template <typename F>
void with_setup(F&& f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(
           UuidKey<Process::ProcessModel>::fromString(looper_uuid)))
      SKIP("Fx not built");
    Setup s{ctx};
    f(s);
  });
}

//! With somebody to answer
template <typename F>
void with_user(F&& f)
{
  with_setup([&](Setup& s) {
    struct Env
    {
      QByteArray skip = qgetenv("SCORE_SANITIZE_SKIP_CHECKS");
      Env() { qunsetenv("SCORE_SANITIZE_SKIP_CHECKS"); }
      ~Env() { qputenv("SCORE_SANITIZE_SKIP_CHECKS", skip); }
    } env;
    if(!score::interactiveSession())
      SKIP("Needs a display");
    f(s);
  });
}

Library::LibraryInterface&
library_handler(const score::GUIApplicationContext& ctx, const QString& uuid)
{
  for(auto& lib : ctx.interfaces<Library::LibraryInterfaceList>())
    if(lib.concreteKey() == UuidKey<Library::LibraryInterface>::fromString(uuid))
      return lib;
  FAIL("No such handler in the library");
  std::abort();
}

Library::LibraryInterface& preset_handler(const score::GUIApplicationContext& ctx)
{
  return library_handler(ctx, preset_handler_uuid);
}

Process::ControlInlet* control_named(Process::ProcessModel& proc, const QString& name)
{
  for(auto* in : proc.inlets())
    if(auto* c = qobject_cast<Process::ControlInlet*>(in); c && c->name() == name)
      return c;
  return nullptr;
}

//! In a nodal box, as this file; null if there is no such process
Process::ProcessModel*
nested(Nodal::Model& host, int id, const QString& uuid, const QString& data)
{
  auto& ctx = score::IDocument::documentContext(host);
  const auto key = UuidKey<Process::ProcessModel>::fromString(uuid);
  if(!ctx.app.interfaces<Process::ProcessFactoryList>().get(key))
    return nullptr;
  CommandDispatcher<>{ctx.commandStack}.submit(new Nodal::CreateNode{
      host, QPointF{}, key, data, Id<Process::ProcessModel>{id}});
  return &host.nodes.at(Id<Process::ProcessModel>{id});
}

const QByteArray qml_script = R"_(import Score
Script {
  ValueOutlet { objectName: "out" }
  LineEdit { objectName: "Text" }
  FileChooser { objectName: "Sound" }
})_";

QMimeData* dragged(const Process::ProcessModel& proc)
{
  auto* mime = new QMimeData;
  JSONReader r;
  r.stream.StartObject();
  r.obj["Path"] = score::IDocument::path(proc);
  r.stream.EndObject();
  mime->setData(score::mime::layerdata(), r.toByteArray());
  mime->setData(score::mime::processpreset(), proc.savePreset().toJson());
  return mime;
}

void run_events()
{
  for(int i = 0; i < 20; i++)
  {
    QApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(5);
  }
}

QByteArray json(const QString& s)
{
  return s.toUtf8();
}
}

TEST_CASE("The files without a path from the preset are written in it", "[presets][files]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Process::Preset p;
    p.data = "[]";
    CHECK(!p.toMimeData().contains("Files"));
    p.files = {"/other/kick.wav"};
    CHECK(p.toMimeData().contains(R"("Files":["/other/kick.wav"])"));
  });
}

TEST_CASE("What a preset stores of its files", "[presets][files]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString root = score::test::canonical(tmp.path());
  const QString presets = root + "/library/presets";
  const QString file = presets + "/Drums.scp";
  REQUIRE(QDir{}.mkpath(presets));
  score::test::write_file(root + "/project/piece.score", "{}");
  score::test::write_file(root + "/project/kick.wav", "project kick");
  score::test::write_file(root + "/a/kick.wav", "kick a");
  score::test::write_file(root + "/b/kick.wav", "kick b");
  score::test::write_file(presets + "/beside.wav", "beside");
  score::test::write_file(root + "/library/medias/lib.wav", "lib");
  const score::PathRoots roots{root + "/project/piece.score", root + "/library"};

  const auto file_of = [](const QString& path) {
    return Process::PresetFile{.path = path, .kind = score::FileKind::Audio};
  };
  const auto with_data = [](const QByteArray& data) {
    Process::Preset p;
    p.data = data;
    return p;
  };
  QString error;
  const auto store = [&](const QByteArray& data, const auto& files, PresetFileMode mode,
                         bool keep = true) {
    Process::PresetCopies copies;
    auto res = Process::storePresetFiles(
        with_data(data), file, files, mode, roots, copies, error);
    if(keep && res)
      copies.keep();
    return res ? std::optional{res->data} : std::nullopt;
  };

  SECTION("a file of the project, beside, in the library, elsewhere")
  {
    const std::vector<Process::PresetFile> files{
        file_of(root + "/project/kick.wav"), file_of(presets + "/beside.wav"),
        file_of(root + "/library/medias/lib.wav"), file_of(root + "/a/kick.wav")};
    const auto data
        = json(QStringLiteral(
                   R"(["<PROJECT>:kick.wav","%1/library/presets/beside.wav",)"
                   R"("%1/library/medias/lib.wav",{"x":["%1/a/kick.wav","kick.wav"]}])")
                   .arg(root));
    const auto e = Process::presetFilesElsewhere(with_data(data), file, files, roots);
    CHECK(e.count == 2);
    CHECK(e.size == 12 + 6);

    CHECK(
        store(data, files, PresetFileMode::Keep).value()
        == R"(["<PRESET>:../../project/kick.wav","<PRESET>:beside.wav",)"
           R"("<LIBRARY>:medias/lib.wav",{"x":["<PRESET>:../../a/kick.wav","kick.wav"]}])");
    CHECK(everything_in(presets) == QStringList{"beside.wav"});

    CHECK(
        store(data, files, PresetFileMode::Copy).value()
        == R"(["<PRESET>:Drums/kick.wav","<PRESET>:beside.wav",)"
           R"("<LIBRARY>:medias/lib.wav",)"
           R"({"x":["<PRESET>:Drums/kick (1).wav","kick.wav"]}])");
    CHECK(contents(presets + "/Drums/kick.wav") == "project kick");
    CHECK(contents(presets + "/Drums/kick (1).wav") == "kick a");
    CHECK(contents(root + "/a/kick.wav") == "kick a");
  }

  SECTION("a file without a path from the preset, as on another drive")
  {
    auto p = with_data(json(QStringLiteral(R"(["%1/project/kick.wav"])").arg(root)));
    p.path = file;
    p.files = {root + "/project/kick.wav"};
    p.resolvePaths();
    CHECK(p.files == QStringList{root + "/project/kick.wav"});
    p.enterProject(roots);
    CHECK(p.data == R"(["<PROJECT>:kick.wav"])");
  }

  SECTION("two files of one name, one of them used twice")
  {
    const std::vector<Process::PresetFile> files{
        file_of(root + "/a/kick.wav"), file_of(root + "/b/kick.wav")};
    const auto data
        = json(QStringLiteral(R"(["%1/a/kick.wav","%1/b/kick.wav","%1/a/kick.wav"])")
                   .arg(root));
    CHECK(Process::presetFilesElsewhere(with_data(data), file, files, roots).count == 2);
    CHECK(
        store(data, files, PresetFileMode::Copy).value()
        == R"(["<PRESET>:Drums/kick.wav","<PRESET>:Drums/kick (1).wav",)"
           R"("<PRESET>:Drums/kick.wav"])");
  }

  SECTION("a folder of its name exists already")
  {
    // The first is the same file, the second another one
    score::test::write_file(presets + "/Drums/kick.wav", "kick a");
    const std::vector<Process::PresetFile> files{
        file_of(root + "/a/kick.wav"), file_of(root + "/b/kick.wav")};
    const auto data
        = json(QStringLiteral(R"(["%1/b/kick.wav","%1/a/kick.wav"])").arg(root));
    CHECK(
        store(data, files, PresetFileMode::Copy, false).value()
        == R"(["<PRESET>:Drums/kick (1).wav","<PRESET>:Drums/kick.wav"])");
    // Not kept: what was there still is, as it was
    CHECK(everything_in(presets) == QStringList{"Drums", "Drums/kick.wav", "beside.wav"});
    CHECK(contents(presets + "/Drums/kick.wav") == "kick a");
  }

  SECTION("a folder is never copied")
  {
    const std::vector<Process::PresetFile> files{
        {.path = root + "/a", .kind = score::FileKind::Folder, .directory = true}};
    const auto data = json(QStringLiteral(R"(["%1/a"])").arg(root));
    CHECK(Process::presetFilesElsewhere(with_data(data), file, files, roots).count == 0);
    for(auto mode : {PresetFileMode::Keep, PresetFileMode::Copy})
      CHECK(store(data, files, mode).value() == R"(["<PRESET>:../../a"])");
    CHECK(everything_in(presets) == QStringList{"beside.wav"});
  }

  SECTION("what is written, missing, or no file of the process")
  {
    auto take = file_of(root + "/project/take.wav");
    take.written = true;
    score::test::write_file(take.path, "take");
    auto gone = file_of(root + "/project/gone.wav");
    gone.missing = true;
    const std::vector<Process::PresetFile> files{take, gone};
    const auto data
        = json(QStringLiteral(
                   R"([ "<PROJECT>:take.wav", "<PROJECT>:gone.wav", "%1/a/kick.wav" ])")
                   .arg(root));
    CHECK(Process::presetFilesElsewhere(with_data(data), file, files, roots).count == 0);
    for(auto mode : {PresetFileMode::Keep, PresetFileMode::Copy})
      CHECK(store(data, files, mode).value() == data);
  }

  SECTION("a file with those it names")
  {
    score::test::write_file(root + "/kit/drumkit.xml", "xml");
    score::test::write_file(root + "/kit/wav/snare.wav", "snare");
    std::vector<Process::PresetFile> files{file_of(root + "/kit/drumkit.xml")};
    files[0].companions = {"wav/snare.wav", "wav/gone.wav"};
    const auto data = json(QStringLiteral(R"(["%1/kit/drumkit.xml"])").arg(root));
    CHECK(Process::presetFilesElsewhere(with_data(data), file, files, roots).size == 3 + 5);
    CHECK(
        store(data, files, PresetFileMode::Copy).value()
        == R"(["<PRESET>:Drums/kit/drumkit.xml"])");
    CHECK(contents(presets + "/Drums/kit/wav/snare.wav") == "snare");
  }

  SECTION("only the UI of a shortened script follows its new name")
  {
    const QString stem(93, 'a');
    const QString placed = stem.chopped(1);
    const QString source = root + "/kit/";
    const QString folder = presets + "/Drums/kit/";
    const QString main = source + stem + ".qml";
    const QString ui = stem + ".ui.qml";
    const QString other = "lib/" + ui;
    score::test::write_file(main, "script");
    score::test::write_file(source + ui, "ui");
    score::test::write_file(source + other, "component");
    score::test::write_file(source + "Other.ui.qml", "other");
    std::vector<Process::PresetFile> files{
        {.path = main,
         .kind = score::FileKind::Script,
         .companions = {other, ui, "Other.ui.qml"}}};
    const auto data = json(QStringLiteral(R"({"Root":"%1"})").arg(main));
    const auto expected = [&](const QString& dir, const QString& name) {
      return json(
          QStringLiteral(R"({"Root":"<PRESET>:Drums/%1/%2.qml"})").arg(dir, name));
    };
    const auto copy = [&] { return store(data, files, PresetFileMode::Copy); };

    SECTION("repeated preset and content saves share the complete copy")
    {
      REQUIRE(copy() == expected("kit", placed));
      CHECK(contents(folder + placed + ".ui.qml") == "ui");
      CHECK_FALSE(QFileInfo::exists(folder + ui));
      CHECK(contents(folder + other) == "component");
      CHECK(contents(folder + "Other.ui.qml") == "other");
      CHECK(copy() == expected("kit", placed));
      Process::PresetCopies copies;
      CHECK(
          Process::storeContentFiles(
              data, presets + "/Drums.layer", files, PresetFileMode::Copy, roots, copies,
              error)
          == expected("kit", placed));
      CHECK_FALSE(QFileInfo::exists(presets + "/Drums/kit (1)"));
    }

    SECTION("a stranded old UI cannot mask a conflicting destination")
    {
      score::test::write_file(folder + placed + ".qml", "script");
      score::test::write_file(folder + ui, "ui");
      score::test::write_file(folder + placed + ".ui.qml", "decoy");
      score::test::write_file(folder + other, "component");
      score::test::write_file(folder + "Other.ui.qml", "other");
      REQUIRE(copy() == expected("kit (1)", placed));
      CHECK(contents(folder + placed + ".ui.qml") == "decoy");
      CHECK(contents(presets + "/Drums/kit (1)/" + placed + ".ui.qml") == "ui");
      CHECK(copy() == expected("kit (1)", placed));
      score::test::write_file(source + other, "changed");
      CHECK(copy() == expected("kit (2)", placed));
    }

    SECTION("removing the UI does not revive it from a previous copy")
    {
      REQUIRE(copy() == expected("kit", placed));
      REQUIRE(QFile::remove(source + ui));
      std::erase(files.front().companions, ui);
      CHECK(copy() == expected("kit (1)", placed));
      CHECK_FALSE(QFileInfo::exists(presets + "/Drums/kit (1)/" + placed + ".ui.qml"));
    }

#if !defined(_WIN32)
    SECTION("the UI belongs to the name used to open a linked script")
    {
      const QString alias = source + "Alias.qml";
      REQUIRE(QFile::link(main, alias));
      score::test::write_file(source + "Alias.ui.qml", "second");
      files.push_back(
          {.path = alias,
           .kind = score::FileKind::Script,
           .companions = {"Alias.ui.qml"}});
      const auto both = json(QStringLiteral(R"(["%1","%2"])").arg(main, alias));
      REQUIRE(store(both, files, PresetFileMode::Copy));
      CHECK(contents(folder + placed + ".ui.qml") == "ui");
      CHECK(contents(presets + "/Drums/kit (1)/Alias.ui.qml") == "second");
    }

    SECTION("a link to the original UI is not an independent copy")
    {
      REQUIRE(copy() == expected("kit", placed));
      const QString path = folder + placed + ".ui.qml";
      REQUIRE(QFile::remove(path));
      REQUIRE(QFile::link(source + ui, path));
      CHECK(copy() == expected("kit (1)", placed));
      CHECK(QFileInfo{path}.isSymLink());
    }

    SECTION("a link cannot redirect the bundle outside the preset folder")
    {
      REQUIRE(QFile::link(root + "/a", presets + "/Drums"));
      CHECK_FALSE(copy());
      CHECK_FALSE(error.isEmpty());
      CHECK(everything_in(root + "/a") == QStringList{"kick.wav"});
      CHECK(store(data, files, PresetFileMode::Keep));
    }
#endif

    SECTION("an independent import occupies the shortened UI name")
    {
      const QString imported = placed + ".ui.qml";
      score::test::write_file(source + imported, "import");
      files.front().companions.push_back(imported);
      const QString alternative = placed + " (1)";
      REQUIRE(copy() == expected("kit", alternative));
      CHECK(contents(folder + imported) == "import");
      CHECK(contents(folder + alternative + ".qml") == "script");
      CHECK(contents(folder + alternative + ".ui.qml") == "ui");
      CHECK(copy() == expected("kit", alternative));
    }
  }

  SECTION("a copy that fails leaves nothing, not even those made before")
  {
    std::vector<Process::PresetFile> files{
        file_of(root + "/a/kick.wav"), file_of(root + "/b/kick.wav")};
    files[1].companions = {"../a/kick.wav"};
    const auto data
        = json(QStringLiteral(R"(["%1/a/kick.wav","%1/b/kick.wav"])").arg(root));
    CHECK_FALSE(store(data, files, PresetFileMode::Copy).has_value());
    CHECK(error.contains("b/kick.wav"));
    CHECK(everything_in(presets) == QStringList{"beside.wav"});
    CHECK(store(data, files, PresetFileMode::Keep).has_value());
  }
}

TEST_CASE("A preset finds its files from another project", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    // One of the same name in both projects: the wrong one was played
    score::test::write_wav(s.root + "/first/kick.wav", 0.05, 0x11);
    auto* second = s.project("second");
    score::test::write_wav(s.root + "/second/kick.wav", 0.05, 0x22);
    auto* proc = Setup::looper(*s.first, s.root + "/first/kick.wav");
    REQUIRE(
        score::test::control_string(*score::test::file_control(*proc))
        == "<PROJECT>:kick.wav");

    SECTION("kept: the file of the first project")
    {
      s.settings.setPresetFiles("Keep");
      REQUIRE(s.model.savePreset(*proc));
      const auto& p = s.saved();
      CHECK(contents(p.path).contains("<PRESET>:../"));
      CHECK_FALSE(contents(p.path).contains("<PROJECT>:"));
      CHECK_FALSE(contents(p.path).contains(s.root.toUtf8()));
      const auto expected = s.root + "/first/kick.wav";
      CHECK(Setup::found(*second, p) == expected);
      CHECK(Setup::found(*second, s.read(p.path)) == expected);
      CHECK(Setup::found(*s.first, p) == expected);
    }

    SECTION("copied: the file with the preset")
    {
      s.settings.setPresetFiles("Copy");
      REQUIRE(s.model.savePreset(*proc));
      const auto& p = s.saved();
      const QFileInfo f{p.path};
      const auto expected
          = f.absolutePath() + "/" + f.completeBaseName() + "/kick.wav";
      CHECK(Setup::found(*second, p) == expected);
      CHECK(contents(expected) == contents(s.root + "/first/kick.wav"));
      // Without the project it comes from
      REQUIRE(QFile::remove(s.root + "/first/kick.wav"));
      CHECK(Setup::found(*second, s.read(p.path)) == expected);
      CHECK(QFileInfo::exists(expected));
    }

    // The process saved keeps its file
    CHECK(
        score::test::control_string(*score::test::file_control(*proc))
        == "<PROJECT>:kick.wav");
  });
}

TEST_CASE("A preset loaded in its own project follows it", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    score::test::write_wav(s.root + "/first/kick.wav", 0.05);
    auto* proc = Setup::looper(*s.first, s.root + "/first/kick.wav");
    s.settings.setPresetFiles("Keep");
    REQUIRE(s.model.savePreset(*proc));
    const auto& saved = s.saved();
    const auto of = [](Process::ProcessModel& p) {
      return score::test::control_string(*score::test::file_control(p));
    };

    // From the list, from its file, and dragged from the library
    s.model.setProcess(saved.key);
    const auto index = s.model.indexOfPreset(s.model.presetRowOf(saved.path));
    const std::unique_ptr<QMimeData> mime{s.model.mimeData({index})};
    REQUIRE(mime);
    const auto json = mime->data(score::mime::processpreset());
    const auto from_mime = Process::Preset::fromJson(
        s.ctx.interfaces<Process::ProcessFactoryList>(), json);
    REQUIRE(from_mime);
    CHECK(from_mime->files == saved.files);
    for(const auto& preset : {saved, s.read(saved.path), *from_mime})
    {
      auto* other = Setup::looper(*s.first, {});
      REQUIRE(Process::loadPreset(*other, preset, s.first->context()));
      CHECK(of(*other) == "<PROJECT>:kick.wav");
      s.first->commandStack().undo();
      CHECK(of(*other).isEmpty());
      s.first->commandStack().redo();
      CHECK(of(*other) == "<PROJECT>:kick.wav");
      // Not a file of that one
      CHECK(Setup::found(*s.project("other"), preset) == s.root + "/first/kick.wav");
    }

    // What says so is in no file
    CHECK_FALSE(contents(saved.path).contains("\"Files\""));
    const QString folder = s.settings.getUserLibraryPath() + "/kits";
    REQUIRE(QDir{}.mkpath(folder));
    REQUIRE(preset_handler(s.ctx).onDrop(*mime, 0, 0, QDir{folder}));
    const auto dropped = QDir{folder}.entryList({"*.scp"});
    REQUIRE(dropped.size() == 1);
    CHECK_FALSE(contents(folder + "/" + dropped[0]).contains("\"Files\""));
    CHECK(contents(folder + "/" + dropped[0]).contains("<PRESET>:../"));
    CHECK(s.read(folder + "/" + dropped[0]).files == saved.files);

    // An old one says nothing: what it has is not touched
    auto old = saved;
    old.files.clear();
    auto* other = Setup::looper(*s.first, {});
    REQUIRE(Process::loadPreset(*other, old, s.first->context()));
    CHECK(of(*other) == s.root + "/first/kick.wav");
    s.first->commandStack().undo();

    // The project is moved
    REQUIRE(Process::loadPreset(*other, saved, s.first->context()));
    const auto id = other->id();
    REQUIRE(s.ctx.docManager.saveDocument(*s.first));
    s.ctx.docManager.forceCloseDocument(s.ctx, *s.first);
    REQUIRE(QDir{}.rename(s.root + "/first", s.root + "/moved"));
    auto* moved = s.ctx.docManager.loadFile(s.ctx, s.root + "/moved/project.score");
    REQUIRE(moved);
    auto& there = score::test::base_interval(*moved).processes.at(id);
    CHECK(
        score::locateFilePath(of(there), moved->context())
        == s.root + "/moved/kick.wav");
  });
}

TEST_CASE("Without a user to answer, files are kept where they are", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    auto* proc = Setup::looper(*s.first, s.kick);
    REQUIRE(s.model.savePreset(*proc));
    const auto& p = s.saved();
    CHECK(contents(p.path).contains("<PRESET>:../"));
    CHECK(s.read(p.path).data == p.data);
    CHECK_FALSE(QFileInfo{QString{p.path}.chopped(4)}.exists());
  });
}

TEST_CASE("Renaming, moving and describing a preset keep its files", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    s.settings.setPresetFiles("Keep");
    REQUIRE(s.model.savePreset(*Setup::looper(*s.first, s.kick)));
    s.model.setProcess(s.saved().key);
    const auto row = [&] { return s.model.presetRowOf(s.saved().path); };
    const auto check = [&] {
      const auto written = contents(s.saved().path);
      CHECK(written.contains("<PRESET>:../"));
      CHECK_FALSE(written.contains(s.root.toUtf8()));
      CHECK(Setup::found(*s.first, s.read(s.saved().path)) == s.kick);
    };
    REQUIRE(s.model.setDescription(row(), "Loud"));
    check();
    REQUIRE(s.model.movePreset(row(), "Drums"));
    check();
    REQUIRE(s.model.setData(s.model.indexOfPreset(row()), "Boom", Qt::EditRole));
    CHECK(s.saved().path.endsWith("/Boom.scp"));
    check();
    const auto p = s.read(s.saved().path);
    CHECK(p.name == "Boom");
    CHECK(p.category == "Drums");
    CHECK(p.description == "Loud");

    // On another drive than its files
    auto json = contents(s.saved().path).trimmed();
    REQUIRE(json.endsWith('}'));
    json.chop(1);
    {
      QFile f{s.saved().path};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(json + R"(,"Files":["/elsewhere/kick.wav"]})");
    }
    REQUIRE(s.model.setDescription(row(), "Soft"));
    CHECK(s.read(s.saved().path).files.contains(QStringLiteral("/elsewhere/kick.wav")));
    CHECK(s.read(s.saved().path).description == "Soft");
  });
}

TEST_CASE("A recorder's preset records in the project it is in", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    auto* proc = score::test::add_process(*s.first, recorder_uuid, {});
    if(!proc)
      SKIP("No recorder");
    Process::ControlInlet* pattern{};
    for(auto* in : proc->inlets())
      if(auto* c = qobject_cast<Process::ControlInlet*>(in); c && c->name() == "File pattern")
        pattern = c;
    REQUIRE(pattern);
    score::test::write_wav(s.root + "/first/take.wav", 0.05);
    pattern->setValue(std::string{"<PROJECT>:take.wav"});
    for(const char* mode : {"Keep", "Copy"})
    {
      s.settings.setPresetFiles(mode);
      REQUIRE(s.model.savePreset(*proc));
      CHECK(contents(s.saved().path).contains("\"<PROJECT>:take.wav\""));
      CHECK_FALSE(QFileInfo::exists(s.saved().path.chopped(4)));
    }
  });
}

TEST_CASE("A recorder's preset saved above a project", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    auto* proc = score::test::add_process(*s.first, recorder_uuid, {});
    if(!proc)
      SKIP("No recorder");
    score::test::write_wav(s.root + "/first/take.wav", 0.05);
    control_named(*proc, "File pattern")->setValue(std::string{"<PROJECT>:take.wav"});

    // Another project would record over that take
    const auto check = [&](const QMimeData& mime, int count) {
      auto& handler = preset_handler(s.ctx);
      REQUIRE(handler.onDrop(mime, 0, 0, QDir{s.root}));
      const auto files = QDir{s.root}.entryList({"*.scp"});
      REQUIRE(files.size() == count);
      for(const auto& f : files)
      {
        const auto written = contents(s.root + "/" + f);
        INFO(written.toStdString());
        CHECK(written.contains("\"<PROJECT>:take.wav\""));
        CHECK_FALSE(written.contains("<PRESET>:"));
      }
    };
    s.settings.setPresetFiles("Keep");
    check(*std::unique_ptr<QMimeData>{dragged(*proc)}, 1);

    // And from the library
    REQUIRE(s.model.savePreset(*proc));
    s.model.setProcess(s.saved().key);
    const auto index = s.model.indexOfPreset(s.model.presetRowOf(s.saved().path));
    check(*std::unique_ptr<QMimeData>{s.model.mimeData({index})}, 2);
  });
}

TEST_CASE("The files of the processes in a process", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    auto* host = qobject_cast<Nodal::Model*>(
        score::test::add_process(*s.first, nodal_uuid, {}));
    REQUIRE(host);
    CommandDispatcher<>{s.first->context().commandStack}.submit(new Nodal::CreateNode{
        *host, QPointF{}, UuidKey<Process::ProcessModel>::fromString(looper_uuid), {},
        Id<Process::ProcessModel>{1}});
    REQUIRE(host->nodes.size() == 1);
    score::test::file_control(*host->nodes.begin())->setValue(s.kick.toStdString());

    s.settings.setPresetFiles("Copy");
    REQUIRE(s.model.savePreset(*host));
    const auto written = contents(s.saved().path);
    CHECK_FALSE(written.contains(s.root.toUtf8()));
    CHECK(written.contains("/kick.wav\""));

    auto* second = s.project("second");
    auto* loaded = qobject_cast<Nodal::Model*>(
        score::test::add_process(*second, nodal_uuid, {}));
    REQUIRE(loaded);
    REQUIRE(Process::loadPreset(*loaded, s.read(s.saved().path), second->context()));
    REQUIRE(loaded->nodes.size() == 1);
    CHECK(
        score::locateFilePath(
            score::test::control_string(
                *score::test::file_control(*loaded->nodes.begin())),
            second->context())
        == s.saved().path.chopped(4) + "/kick.wav");
  });
}

TEST_CASE("The question of a preset saved", "[presets][files][gui]")
{
  with_user([](Setup& s) {
    const auto before = everything_in(s.settings.getUserPresetsPath());
    auto* proc = Setup::looper(*s.first, s.kick);

    SECTION("cancelled: nothing is left")
    {
      Answer a{""};
      CHECK_FALSE(s.model.savePreset(*proc));
      CHECK(a.asked == 1);
      CHECK(a.text.contains("kick.wav") == false);
      CHECK(everything_in(s.settings.getUserPresetsPath()) == before);
      CHECK(s.presets().empty());
      CHECK(s.settings.getPresetFiles() == "Ask");
    }

    SECTION("answered: the next default is the last answer")
    {
      Answer keep{"keepPresetFiles"};
      REQUIRE(s.model.savePreset(*proc));
      CHECK(keep.asked == 1);
      CHECK(keep.byDefault == "copyPresetFiles");
      CHECK(contents(s.saved().path).contains("<PRESET>:../"));
      keep.button = "copyPresetFiles";
      REQUIRE(s.model.savePreset(*proc));
      CHECK(keep.asked == 2);
      CHECK(keep.byDefault == "keepPresetFiles");
      CHECK(s.presets().size() == 2);
      CHECK(s.settings.getPresetFiles() == "Ask");
    }

    SECTION("always: not asked again, until the settings say so")
    {
      Answer a{"copyPresetFiles", true};
      REQUIRE(s.model.savePreset(*proc));
      CHECK(s.settings.getPresetFiles() == "Copy");
      REQUIRE(s.model.savePreset(*proc));
      CHECK(a.asked == 1);
      s.settings.setPresetFiles("Ask");
      REQUIRE(s.model.savePreset(*proc));
      CHECK(a.asked == 2);
    }

    SECTION("a file that goes away meanwhile")
    {
      score::test::file_control(*proc)->setValue(std::string{"<PROJECT>:kick.wav"});
      score::test::write_wav(s.root + "/first/kick.wav", 0.05);
      Answer a{"copyPresetFiles"};
      QTimer::singleShot(0, [&] { QFile::remove(s.root + "/first/kick.wav"); });
      CHECK_FALSE(s.model.savePreset(*proc));
      CHECK(a.asked == 1);
      CHECK(everything_in(s.settings.getUserPresetsPath()) == before);

      // Missing before: as it is, and not asked about
      REQUIRE(s.model.savePreset(*proc));
      CHECK(a.asked == 1);
      CHECK(contents(s.saved().path).contains("\"<PROJECT>:kick.wav\""));
    }

    SECTION("not asked when no file is elsewhere")
    {
      Answer a{""};
      auto* control = score::test::file_control(*proc);
      control->setValue(std::string{});
      REQUIRE(s.model.savePreset(*proc));
      score::test::write_wav(s.settings.getUserLibraryPath() + "/medias/a.wav", 0.05);
      control->setValue(
          QString{s.settings.getUserLibraryPath() + "/medias/a.wav"}.toStdString());
      REQUIRE(s.model.savePreset(*proc));
      CHECK(a.asked == 0);
    }

    SECTION("a copy that fails is told, and no preset is written")
    {
      REQUIRE(s.model.savePreset(*Setup::looper(*s.first, {})));
      const auto folder = QFileInfo{s.saved().path}.absolutePath();
      // A file where its folder has to be
      const auto next = proc->metadata().getName();
      proc->metadata().setName("Blocked");
      REQUIRE(next != "Blocked");
      score::test::write_file(folder + "/Blocked", "in the way");
      const auto there = everything_in(folder);
      score::Notifications::instance().clear();
      Answer a{"copyPresetFiles"};
      CHECK_FALSE(s.model.savePreset(*proc));
      CHECK(everything_in(folder) == there);
      CHECK(s.presets().size() == 1);
      REQUIRE(score::Notifications::instance().active().size() == 1);
      CHECK(
          score::Notifications::instance().active()[0].content.kind
          == score::NotificationKind::Error);
    }
  });
}

TEST_CASE("The question of a preset dropped", "[presets][files][gui]")
{
  with_user([](Setup& s) {
    const std::unique_ptr<QMimeData> mime{dragged(*Setup::looper(*s.first, s.kick))};

    SECTION("in the presets: once the drag has ended")
    {
      Answer a{"copyPresetFiles"};
      CHECK(s.model.dropMimeData(mime.get(), Qt::CopyAction, -1, -1, {}));
      CHECK(a.asked == 0);
      CHECK(s.presets().empty());
      run_events();
      CHECK(a.asked == 1);
      REQUIRE(s.presets().size() == 1);
      CHECK(QFileInfo::exists(s.saved().path.chopped(4) + "/kick.wav"));
    }

    SECTION("in a folder of the library")
    {
      auto* const handler = &preset_handler(s.ctx);
      const QString folder = s.settings.getUserLibraryPath() + "/kits";
      REQUIRE(QDir{}.mkpath(folder));

      Answer a{""};
      CHECK(handler->onDrop(*mime, 0, 0, QDir{folder}));
      run_events();
      CHECK(a.asked == 1);
      CHECK(everything_in(folder).isEmpty());

      a.button = "copyPresetFiles";
      CHECK(handler->onDrop(*mime, 0, 0, QDir{folder}));
      run_events();
      CHECK(a.asked == 2);
      const auto scp = QDir{folder}.entryList({"*.scp"});
      REQUIRE(scp.size() == 1);
      CHECK(
          Setup::found(*s.project("second"), s.read(folder + "/" + scp[0]))
          == folder + "/" + QString{scp[0]}.chopped(4) + "/kick.wav");
    }
  });
}

TEST_CASE("Presets made before still load", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    // As 3.9.1 writes them: named beside, in the project, by an absolute path
    const auto preset = [&](const QString& name, const QString& path) {
      const QString file = s.root + "/library/packages/user/presets/" + name + ".scp";
      score::test::write_file(
          file, QStringLiteral(
                    R"({"Key":{"Uuid":"%1","Effect":""},"Name":"%2",)"
                    R"("Preset":[[20,{"String":"%3"},"Loop file"]]})")
                    .arg(looper_uuid, name, path)
                    .toUtf8());
      return s.read(file);
    };
    const auto folder = s.settings.getUserPresetsPath();
    score::test::write_wav(folder + "/beside.wav", 0.05);
    CHECK(
        Setup::found(*s.first, preset("Beside", "<PRESET>:beside.wav"))
        == folder + "/beside.wav");
    CHECK(Setup::found(*s.first, preset("Absolute", s.kick)) == s.kick);
    CHECK(
        Setup::found(*s.first, preset("Project", "<PROJECT>:kick.wav"))
        == s.root + "/first/kick.wav");
  });
}

TEST_CASE("Loading a preset renames nothing", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    // Under the folder of the project, but text: the script would get it as it is
    const QString text = s.root + "/first/out.txt";
    score::test::write_file(text, "out");
    auto* proc = score::test::add_process(*s.first, js_uuid, qml_script);
    if(!proc)
      SKIP("No JS");
    auto* line = control_named(*proc, "Text");
    REQUIRE(line);
    line->setValue(text.toStdString());
    auto preset = proc->savePreset();
    REQUIRE(preset.data.contains("\"State\":"));
    const QByteArray state
        = "\"State\":[[\"out\",{\"String\":\"" + text.toUtf8() + "\"}]]";
    preset.data.replace("\"State\":[]", state);
    REQUIRE(preset.data.contains("\"out\""));

    line->setValue(std::string{});
    REQUIRE(Process::loadPreset(*proc, preset, s.first->context()));
    line = control_named(*proc, "Text");
    CHECK(score::test::control_string(*line) == text);
    CHECK(proc->savePreset().data == preset.data);

    // The state it is in already: nothing to do, nor to undo
    const auto recalled = Process::stateBeyondControls(*proc);
    REQUIRE(!recalled.isEmpty());
    const auto before = s.first->commandStack().currentIndex();
    for(int i = 0; i < 2; i++)
      Process::applyStateBeyondControls(*proc, recalled);
    CHECK(s.first->commandStack().currentIndex() == before);

    // From another one: a command, and none the second time
    auto empty = preset;
    empty.data.replace(state, "\"State\":[]");
    REQUIRE(Process::loadPreset(*proc, empty, s.first->context()));
    REQUIRE(Process::stateBeyondControls(*proc) != recalled);
    const auto left = s.first->commandStack().currentIndex();
    for(int i = 0; i < 2; i++)
      Process::applyStateBeyondControls(*proc, recalled);
    CHECK(s.first->commandStack().currentIndex() == left + 1);
    CHECK(proc->savePreset().data.contains(state));
  });
}

TEST_CASE("Only the files of a preset are renamed", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    const QString sound = s.root + "/first/kick.wav";
    const QString text = s.root + "/first/out.txt";
    score::test::write_wav(sound, 0.05);
    score::test::write_file(text, "out");
    auto* proc = score::test::add_process(*s.first, js_uuid, qml_script);
    if(!proc)
      SKIP("No JS");
    control_named(*proc, "Sound")->setValue(sound.toStdString());
    control_named(*proc, "Text")->setValue(text.toStdString());
    s.settings.setPresetFiles("Keep");
    REQUIRE(s.model.savePreset(*proc));
    CHECK(s.saved().files == QStringList{sound});

    auto* other = score::test::add_process(*s.first, js_uuid, qml_script);
    REQUIRE(Process::loadPreset(*other, s.saved(), s.first->context()));
    CHECK(
        score::test::control_string(*control_named(*other, "Sound"))
        == "<PROJECT>:kick.wav");
    CHECK(score::test::control_string(*control_named(*other, "Text")) == text);

    // The limit: a text that is the path of one of the files is taken for it
    control_named(*proc, "Text")->setValue(sound.toStdString());
    s.ctx.applicationPlugin<Process::ApplicationPlugin>().clearPresets();
    REQUIRE(s.model.savePreset(*proc));
    REQUIRE(Process::loadPreset(*other, s.saved(), s.first->context()));
    CHECK(
        score::test::control_string(*control_named(*other, "Text"))
        == "<PROJECT>:kick.wav");
  });
}

TEST_CASE("Scripts and shaders in a preset", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    const auto in_project = [&](const QString& name, const QByteArray& text) {
      const QString path = s.root + "/first/" + name;
      score::test::write_file(path, text);
      return path;
    };
    auto* host = qobject_cast<Nodal::Model*>(
        score::test::add_process(*s.first, nodal_uuid, {}));
    REQUIRE(host);

    QString uuid, file, name;
    bool copyable = false;
    SECTION("js")
    {
      uuid = js_uuid;
      file = in_project("s.qml", qml_script);
      copyable = true;
    }
    SECTION("pd")
    {
      uuid = pd_uuid;
      file = in_project("p.pd", "#N canvas 0 50 450 300 12;\n");
      copyable = true;
    }
    SECTION("faust")
    {
      uuid = faust_uuid;
      file = in_project("f.dsp", "process = _;\n");
    }
    SECTION("isf")
    {
      uuid = isf_uuid;
      file = in_project(
          "i.fs", "/*{ \"ISFVSN\": \"2\", \"INPUTS\": [] }*/\n"
                  "void main() { gl_FragColor = vec4(1.); }\n");
    }
    SECTION("vsa")
    {
      uuid = vsa_uuid;
      file = in_project("v.vs", "void main() { gl_Position = vec4(vertexId); }\n");
    }
    SECTION("csf")
    {
      uuid = csf_uuid;
      file = in_project(
          "c.cs", "/*{ \"MODE\": \"COMPUTE_SHADER\", \"RESOURCES\": [], "
                  "\"PASSES\": [] }*/\nvoid main() { }\n");
    }
    if(!nested(*host, 1, uuid, file))
      SKIP("Not in this build");

    // What the consolidation of a project says is as it was: a script and an import
    // folder that the other computer has to have, nothing of an embedded shader
    const auto report = Process::analyzeProjectFiles(s.first->context(), {});
    const int reported = uuid == js_uuid || uuid == pd_uuid || uuid == faust_uuid;
    CHECK(int(report.entries.size()) == reported);
    CHECK(
        report.count(Process::FileAction::Unsupported)
        == (uuid == js_uuid || uuid == faust_uuid));

    for(const bool copied : {false, true})
    {
      INFO("copied: " << copied);
      s.settings.setPresetFiles(copied ? "Copy" : "Keep");
      s.ctx.applicationPlugin<Process::ApplicationPlugin>().clearPresets();
      REQUIRE(s.model.savePreset(*host));
      const auto& p = s.saved();
      const auto written = contents(p.path);
      INFO(written.toStdString());
      CHECK(written.contains("<PRESET>:"));
      CHECK_FALSE(written.contains("<PROJECT>:"));
      CHECK_FALSE(written.contains(s.root.toUtf8()));
      const QString copy = p.path.chopped(4) + "/" + QFileInfo{file}.fileName();
      CHECK(QFileInfo::exists(copy) == (copied && copyable));
      // In the library, which the preset is in
      const QString named = copied && copyable
                                ? copy.mid(QString{s.root + "/library/"}.size())
                                : QString{s.root + "/first"};
      CHECK(p.data.contains(named.toUtf8()));
    }
  });
}

TEST_CASE("The patch of a Pd process", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    const QString patch = s.root + "/first/p.pd";
    score::test::write_file(patch, "#N canvas 0 50 450 300 12;\n");
    auto* proc = score::test::add_process(*s.first, pd_uuid, patch);
    if(!proc)
      SKIP("No Pd");
    for(const bool copied : {false, true})
    {
      INFO("copied: " << copied);
      s.settings.setPresetFiles(copied ? "Copy" : "Keep");
      s.ctx.applicationPlugin<Process::ApplicationPlugin>().clearPresets();
      REQUIRE(s.model.savePreset(*proc));
      const auto& p = s.saved();
      CHECK_FALSE(contents(p.path).contains(s.root.toUtf8()));
      const QString expected = copied ? QString{p.path.chopped(4) + "/p.pd"} : patch;
      CHECK(QFileInfo::exists(expected));
      const auto read = s.read(p.path);
      CHECK(read.key.effect == expected);
      CHECK(p.key.effect == expected);
      // Shown with those of the process it is saved from, if it has the same patch;
      // and still named so once it is described
      CHECK(proc->presetMatches(read) == !copied);
      REQUIRE(s.model.setDescription(s.model.presetRowOf(p.path), "One"));
      CHECK_FALSE(contents(p.path).contains(s.root.toUtf8()));
      CHECK(s.read(p.path).key.effect == expected);
      if(!copied)
      {
        s.model.setProcess(p.key);
        const std::unique_ptr<QMimeData> mime{
            s.model.mimeData({s.model.indexOfPreset(s.model.presetRowOf(p.path))})};
        const QString folder = s.root + "/library/kits";
        REQUIRE(QDir{}.mkpath(folder));
        REQUIRE(preset_handler(s.ctx).onDrop(*mime, 0, 0, QDir{folder}));
        const auto dropped = QDir{folder}.entryList({"*.scp"});
        REQUIRE(dropped.size() == 1);
        CHECK_FALSE(contents(folder + "/" + dropped[0]).contains(s.root.toUtf8()));
        CHECK(s.read(folder + "/" + dropped[0]).key.effect == expected);
      }

      auto* other = score::test::add_process(*s.first, pd_uuid, {});
      REQUIRE(other);
      REQUIRE(Process::loadPreset(*other, read, s.first->context()));
      CHECK(other->effect() == expected);
    }
  });
}

TEST_CASE("The script of a JS process", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    const QString project = s.root + "/first";
    const QString file = project + "/s.qml";
    QByteArray import;
    QStringList with{"s.qml", "s.ui.qml"};
    SECTION("scripts")
    {
      import = "import \"lib/a.js\" as A\nimport 'lib/c.mjs' as C";
      with += QStringList{"lib/a.js", "lib/b.js", "lib/c.mjs", "lib/d.mjs"};
    }
    SECTION("its own folder")
    {
      import = "import \".\" as Here";
      with += "Other.qml";
    }
    // Beside the file, a component has no import
    QByteArray uses;
    SECTION("components of its folder")
    {
      uses = "  Knob { }\n";
      with += QStringList{"Knob.qml", "Cap.qml"};
    }
    score::test::write_file(
        file, QByteArray{qml_script}
                  .replace("import Score", QByteArray{"import Score\n" + import})
                  .replace("Script {\n", QByteArray{"Script {\n" + uses}));
    score::test::write_file(
        project + "/Knob.qml",
        "import QtQml\nQtObject { property QtObject cap: Cap { } }\n");
    score::test::write_file(project + "/Cap.qml", "import QtQml\nQtObject { }\n");
    score::test::write_file(project + "/s.ui.qml", "import Score.UI\nScriptUI { }");
    score::test::write_file(project + "/Other.qml", "import QtQml\nQtObject { }\n");
    score::test::write_file(project + "/data.csv", "1,2\n");
    score::test::write_file(
        project + "/lib/a.js", ".import 'b.js' as B\nvar a = B.b;\n");
    score::test::write_file(project + "/lib/b.js", "var b = 1;\n");
    score::test::write_file(
        project + "/lib/c.mjs", "import { d } from \"./d.mjs\";\nexport const c = d;\n");
    score::test::write_file(project + "/lib/d.mjs", "export const d = 1;\n");
    auto* proc = score::test::add_process(*s.first, js_uuid, file);
    if(!proc)
      SKIP("No JS");
    REQUIRE(proc->effect() == file);
    REQUIRE(control_named(*proc, "Sound"));

    s.settings.setPresetFiles("Copy");
    REQUIRE(s.model.savePreset(*proc));
    const auto read = s.read(s.saved().path);
    const QString folder = s.saved().path.chopped(4) + "/first/";
    CHECK_FALSE(contents(s.saved().path).contains(s.root.toUtf8()));
    CHECK(read.key.effect == folder + "s.qml");
    for(const auto& f : with)
    {
      INFO(f.toStdString());
      CHECK(QFileInfo::exists(folder + f));
    }
    CHECK_FALSE(QFileInfo::exists(folder + "data.csv"));
    // Those it names, not all there are
    if(!uses.isEmpty())
      CHECK_FALSE(QFileInfo::exists(folder + "Other.qml"));
    // Another file, whatever is in it
    CHECK_FALSE(proc->presetMatches(read));

    // With nothing of the first project
    s.ctx.docManager.forceCloseDocument(s.ctx, *s.first);
    REQUIRE(QDir{project}.removeRecursively());
    auto* second = s.project("second");
    auto* other = score::test::add_process(*second, js_uuid, {});
    REQUIRE(other);
    REQUIRE(Process::loadPreset(*other, read, second->context()));
    CHECK(other->effect() == folder + "s.qml");
    CHECK(control_named(*other, "Sound"));
  });
}

TEST_CASE("The name of a preset and that of its file", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    const auto made = Setup::looper(*s.first, {})->savePreset();
    const QString folder = s.settings.getUserPresetsPath() + "/Any";
    struct
    {
      const char* name;
      const char* file;
    } names[]{{"A/B", "A_B"},     {"../../out", "_._.._out"}, {"..", "_"},
              {"a:b?", "a_b_"},   {"C:\\x", "C__x"},          {".hidden", "_hidden"},
              {"Kick 1", "Kick 1"}};
    for(const auto& [name, file] : names)
    {
      INFO(name);
      Library::NewPreset p{made, folder, {}, {}};
      p.preset.name = name;
      const auto before = everything_in(s.root);
      for(int i = 0; i < 2; i++)
      {
        const auto saved = Library::saveNewPreset(p);
        REQUIRE(saved);
        const QFileInfo made{saved->path};
        CHECK(made.absolutePath() == folder);
        if(i == 0)
          CHECK(made.completeBaseName() == file);
        // Its own, unless that of its file is the same with a number
        const QString expected = QLatin1String(name) == QLatin1String(file)
                                     ? made.completeBaseName()
                                     : QString{name};
        CHECK(saved->name == expected);
        CHECK(s.read(saved->path).name == expected);
      }
      const int dirs = before.contains("library/packages/user/presets/Any") ? 0 : 1;
      CHECK(everything_in(s.root).size() == before.size() + 2 + dirs);
    }

    // It keeps it when it is described
    Library::NewPreset p{made, folder, {}, {}};
    p.preset.name = "C/D";
    auto saved = Library::saveNewPreset(p);
    REQUIRE(saved);
    const auto path = saved->path;
    s.ctx.applicationPlugin<Process::ApplicationPlugin>().addPreset(std::move(*saved));
    REQUIRE(s.model.setDescription(s.model.presetRowOf(path), "One"));
    CHECK(s.read(path).name == "C/D");
    CHECK(s.read(path).description == "One");
  });
}

TEST_CASE("A path typed relative to the project", "[presets][files][gui]")
{
  with_setup([](Setup& s) {
    score::test::write_wav(s.root + "/first/kick.wav", 0.05);
    auto* proc = Setup::looper(*s.first, {});
    score::test::file_control(*proc)->setValue(std::string{"kick.wav"});
    proc->metadata().setName("kick.wav");
    s.settings.setPresetFiles("Keep");
    REQUIRE(s.model.savePreset(*proc));
    const auto& p = s.saved();
    CHECK(p.name == "kick.wav");
    CHECK(contents(p.path).contains("<PRESET>:../"));
    CHECK(Setup::found(*s.project("second"), p) == s.root + "/first/kick.wav");
  });
}

TEST_CASE("A preset made while the question is asked is kept", "[presets][files][gui]")
{
  with_user([](Setup& s) {
    auto* proc = Setup::looper(*s.first, s.kick);
    // Where it will be
    auto* empty = Setup::looper(*s.first, {});
    empty->metadata().setName("Here");
    REQUIRE(s.model.savePreset(*empty));
    const auto folder = QFileInfo{s.saved().path}.absolutePath();

    proc->metadata().setName("Kick");
    Answer a{"keepPresetFiles"};
    QTimer::singleShot(0, [&] { score::test::write_file(folder + "/Kick.scp", "mine"); });
    REQUIRE(s.model.savePreset(*proc));
    CHECK(a.asked == 1);
    CHECK(contents(folder + "/Kick.scp") == "mine");
    CHECK(QFileInfo::exists(folder + "/Kick (1).scp"));
  });
}

namespace
{
//! What saves a part of a score in a file
enum class Content
{
  TimelineSnippet,
  NodeSnippet,
  Scenario,
  Layer
};
constexpr Content all_contents[]{
    Content::TimelineSnippet, Content::NodeSnippet, Content::Scenario, Content::Layer};

//! With a file, in a box of the first project or, for a node or a layer, beside it
struct Saved
{
  Setup& s;
  Content content;
  Process::ProcessModel* looper{};
  Scenario::IntervalModel* box{};
  QString folder{s.settings.getUserLibraryPath() + "/kits"};

  Saved(Setup& setup, Content c, const QString& file)
      : s{setup}
      , content{c}
  {
    auto& doc = *s.first;
    REQUIRE(QDir{}.mkpath(folder));
    if(c == Content::NodeSnippet || c == Content::Layer)
    {
      looper = Setup::looper(doc, file);
      return;
    }
    auto& scenario = safe_cast<Scenario::ProcessModel&>(
        *score::test::base_interval(doc).processes.begin());
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    box = &m.createBox(scenario, TimeVal::fromMsecs(100), TimeVal::fromMsecs(900), 0.5);
    looper = m.createProcess(
        *box, UuidKey<Process::ProcessModel>::fromString(looper_uuid), {}, {});
    m.commit();
    REQUIRE(looper);
    score::test::file_control(*looper)->setValue(
        score::relativizeFilePath(file, doc.context()).toStdString());
  }

  //! As it is copied, or dragged
  QByteArray copied() const
  {
    const auto& ctx = s.first->context();
    s.ctx.docManager.setCurrentDocument(s.ctx, s.first);
    JSONReader r;
    if(content == Content::Layer)
    {
      r.stream.StartObject();
      Process::copyProcess(r, *looper);
      r.obj["Path"] = score::IDocument::path(*looper);
      r.obj["Duration"] = 1000.;
      r.obj["SlotIndex"] = 0;
      r.stream.EndObject();
    }
    else if(content == Content::NodeSnippet)
    {
      ctx.selectionStack.pushNewSelection(Selection{looper});
      REQUIRE(Scenario::copySelectedProcesses(r, ctx));
    }
    else
    {
      ctx.selectionStack.pushNewSelection(Selection{box});
      Scenario::copySelectedScenarioElements(
          r, safe_cast<const Scenario::ProcessModel&>(*box->parent()));
    }
    ctx.selectionStack.pushNewSelection({});
    return r.toByteArray();
  }

  //! The file, none if it was not saved
  std::optional<QString> save(const QString& name = "Kit") const
  {
    const auto json = copied();
    if(content == Content::TimelineSnippet || content == Content::NodeSnippet)
      return Scenario::writeSnippet(
          json, s.settings.getUserLibraryPath(), name, nullptr, &s.first->context());

    const bool layer = content == Content::Layer;
    const auto before = everything_in(folder);
    QMimeData mime;
    mime.setData(layer ? score::mime::layerdata() : score::mime::scenariodata(), json);
    if(!library_handler(s.ctx, layer ? layer_handler_uuid : scenario_handler_uuid)
            .onDrop(mime, 0, 0, QDir{folder}))
      return {};
    run_events();
    for(const auto& file : everything_in(folder))
      if(!before.contains(file) && file.endsWith(layer ? ".layer" : ".scenario"))
        return folder + "/" + file;
    return {};
  }

  //! What its process has once it is loaded in the document, as it is stored
  QString loaded(score::Document& doc, const QString& file) const
  {
    s.ctx.docManager.setCurrentDocument(s.ctx, &doc);
    auto& root = score::test::base_interval(doc);
    std::vector<Id<Process::ProcessModel>> before;
    for(const auto& p : root.processes)
      before.push_back(p.id());
    if(content == Content::Layer)
    {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(file)});
      REQUIRE(s.ctx.interfaces<Scenario::IntervalDropHandlerList>().drop(
          doc.context(), root, {}, mime));
    }
    else
    {
      REQUIRE(Scenario::insertSnippetInInterval(doc.context(), root, {}, file));
    }
    for(auto& p : root.processes)
      if(!ossia::contains(before, p.id()))
        return score::test::control_string(*score::test::file_control(p));
    FAIL("nothing was loaded");
    return {};
  }
  QString found(score::Document& doc, const QString& file) const
  {
    return score::locateFilePath(loaded(doc, file), doc.context());
  }
};
}

TEST_CASE(
    "Snippets and layers find their files from another project",
    "[presets][files][snippets][gui]")
{
  for(const auto content : all_contents)
    DYNAMIC_SECTION("content " << int(content))
    {
      with_setup([content](Setup& s) {
        const QString kick = s.root + "/first/kick.wav";
        score::test::write_wav(kick, 0.05, 0x11);
        auto* second = s.project("second");
        score::test::write_wav(s.root + "/second/kick.wav", 0.05, 0x22);
        const Saved c{s, content, kick};
        const auto stored = [&] {
          return score::test::control_string(*score::test::file_control(*c.looper));
        };
        REQUIRE(stored() == "<PROJECT>:kick.wav");

        // Kept: absolute, so that it can be moved
        s.settings.setPresetFiles("Keep");
        const auto kept = c.save();
        REQUIRE(kept);
        CHECK(contents(*kept).contains(kick.toUtf8()));
        CHECK_FALSE(contents(*kept).contains("<PROJECT>:"));
        CHECK_FALSE(contents(*kept).contains("<PRESET>:"));
        CHECK(c.loaded(*second, *kept) == kick);
        const QString moved = s.root + "/away." + QFileInfo{*kept}.suffix();
        REQUIRE(QFile::copy(*kept, moved));
        CHECK(c.loaded(*second, moved) == kick);
        // In its own project it follows it
        CHECK(c.loaded(*s.first, *kept) == "<PROJECT>:kick.wav");

        // Copied, in a folder of its name
        s.settings.setPresetFiles("Copy");
        const auto copied = c.save("Other");
        REQUIRE(copied);
        const QString copy = QFileInfo{*copied}.absolutePath() + "/"
                             + QFileInfo{*copied}.completeBaseName() + "/kick.wav";
        CHECK(contents(*copied).contains("<PRESET>:"));
        CHECK_FALSE(contents(*copied).contains("<PROJECT>:"));
        CHECK(contents(copy) == contents(kick));
        CHECK(stored() == "<PROJECT>:kick.wav");
        REQUIRE(QFile::remove(kick));
        CHECK(c.found(*second, *copied) == copy);
        CHECK(c.found(*s.first, *copied) == copy);
        // With its folder
        REQUIRE(QDir{}.mkpath(s.root + "/usb"));
        const QString there = s.root + "/usb/" + QFileInfo{*copied}.fileName();
        REQUIRE(QFile::rename(*copied, there));
        REQUIRE(
            QDir{}.rename(QFileInfo{copy}.absolutePath(), there.section('.', 0, -2)));
        CHECK(c.found(*second, there) == there.section('.', 0, -2) + "/kick.wav");
      });
    }
}

TEST_CASE(
    "Snippets and layers without a file to ask about are as before",
    "[presets][files][snippets][gui]")
{
  for(const auto content : all_contents)
    DYNAMIC_SECTION("content " << int(content))
    {
      with_user([content](Setup& s) {
        const QString sample = s.settings.getUserLibraryPath() + "/medias/a.wav";
        score::test::write_wav(sample, 0.05);
        Answer a{""};
        for(const QString& file : {QString{}, sample})
        {
          const Saved c{s, content, file};
          const auto saved = c.save();
          REQUIRE(saved);
          CHECK(a.asked == 0);
          CHECK_FALSE(QFileInfo::exists(saved->section('.', 0, -2)));
          CHECK(c.found(*s.first, *saved) == file);
          REQUIRE(QFile::remove(*saved));
        }

        // One saved before: what it has is not touched
        const Saved c{s, content, s.kick};
        const QString old
            = s.root + "/old." + (content == Content::Layer ? "layer" : "scenario");
        for(const QByteArray path : {"<PROJECT>:kick.wav", "kick.wav"})
        {
          auto json = c.copied();
          if(content == Content::Layer)
          {
            auto doc = readJson(json);
            doc.RemoveMember("PID");
            json = jsonToByteArray(doc);
          }
          json.replace(s.kick.toUtf8(), path);
          score::test::write_file(old, json);
          CHECK(c.loaded(*s.first, old).toUtf8() == path);
          CHECK(
              Process::loadContentFiles(json, old, score::pathRoots(s.first->context()))
              == json);
        }
      });
    }
}

TEST_CASE("The question of a snippet or a layer", "[presets][files][snippets][gui]")
{
  for(const auto content : all_contents)
    DYNAMIC_SECTION("content " << int(content))
    {
      with_user([content](Setup& s) {
        const Saved c{s, content, s.kick};
        const auto library = s.settings.getUserLibraryPath();
        const auto before = everything_in(library);
        const auto files = [&] {
          auto all = everything_in(library);
          all.removeIf(
              [&](const QString& f) { return QFileInfo{library + "/" + f}.isDir(); });
          return all;
        };
        const auto none = files();

        Answer a{""};
        CHECK_FALSE(c.save());
        CHECK(a.asked == 1);
        CHECK(files() == none);

        a.button = "keepPresetFiles";
        const auto kept = c.save("Kept");
        REQUIRE(kept);
        CHECK(a.asked == 2);
        CHECK(contents(*kept).contains(s.kick.toUtf8()));

        a.button = "copyPresetFiles";
        const auto copied = c.save("Copied");
        REQUIRE(copied);
        CHECK(a.asked == 3);
        CHECK(a.byDefault == "keepPresetFiles");
        CHECK(QFileInfo::exists(copied->section('.', 0, -2) + "/kick.wav"));
      });
    }
}

TEST_CASE("The files of all that a snippet holds", "[presets][files][snippets][gui]")
{
  with_setup([](Setup& s) {
    // In a box: a recorder of the project, and a nodal box with a sound of it
    const QString kick = s.root + "/first/kick.wav";
    score::test::write_wav(kick, 0.05);
    const Saved c{s, Content::TimelineSnippet, kick};
    const QString take = s.root + "/first/take.wav";
    score::test::write_wav(take, 0.05);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, s.first->context()};
    auto* recorder = m.createProcess(
        *c.box, UuidKey<Process::ProcessModel>::fromString(recorder_uuid), {}, {});
    auto* host = qobject_cast<Nodal::Model*>(m.createProcess(
        *c.box, UuidKey<Process::ProcessModel>::fromString(nodal_uuid), {}, {}));
    m.commit();
    REQUIRE(recorder);
    REQUIRE(host);
    control_named(*recorder, "File pattern")
        ->setValue(std::string{"<PROJECT>:take.wav"});
    auto* inside = nested(*host, 1, looper_uuid, {});
    REQUIRE(inside);
    score::test::file_control(*inside)->setValue(s.kick.toStdString());

    s.settings.setPresetFiles("Copy");
    const auto file = c.save();
    REQUIRE(file);
    CHECK(
        QDir{file->section('.', 0, -2)}.entryList(QDir::Files)
        == QStringList{"kick (1).wav", "kick.wav"});
    // It records in the project that is open
    CHECK(contents(*file).contains("\"<PROJECT>:take.wav\""));
    CHECK_FALSE(contents(*file).contains(s.root.toUtf8()));

    // One that replaces it, whose files are the same
    Answer yes{""};
    const auto again = everything_in(file->section('/', 0, -2));
    if(score::interactiveSession())
      REQUIRE(c.save());
    CHECK(everything_in(file->section('/', 0, -2)) == again);
  });
}

namespace
{
using score::test::settle;

//! An audio cable between two nodes of a box. Keep only IDs across undo and reload.
struct CableTarget
{
  Id<Process::ProcessModel> from, to;
  Id<Process::Cable> original;
  static constexpr auto type = Process::CableType::ImmediateGlutton;

  Dataflow::CableItem* prepare(
      score::Document& doc, Scenario::ScenarioDocumentPresenter& pres,
      const UuidKey<Process::ProcessModel>& key)
  {
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc.context()};
    auto& box = m.createBox(
        score::test::base_scenario(doc), TimeVal::fromMsecs(100),
        TimeVal::fromMsecs(4100), 0.3);
    const auto* a = m.createProcess(box, key, {}, {50., 50.});
    const auto* b = m.createProcess(box, key, {}, {650., 50.});
    REQUIRE(a);
    REQUIRE(b);
    from = a->id();
    to = b->id();
    const auto* out = Scenario::firstOutletOfType(*a, Process::PortType::Audio);
    const auto* in = Scenario::firstInletOfType(*b, Process::PortType::Audio);
    REQUIRE(out);
    REQUIRE(in);
    const auto& cable = m.createCable(sm, *out, *in, type);
    original = cable.id();
    m.commit();
    pres.setDisplayedInterval(&box);
    pres.setNodalMode(true);
    settle();
    REQUIRE(pres.isNodal());
    pres.recenter();
    settle();
    for(auto* item : pres.view().view().scene()->items())
      if(auto* c = qgraphicsitem_cast<Dataflow::CableItem*>(item);
         c && &c->model() == &cable)
        return c;
    return nullptr;
  }

  Process::ProcessModel* check(score::Document& doc, bool inserted) const
  {
    auto& scenario = score::test::base_scenario(doc);
    REQUIRE(scenario.intervals.size() == 1);
    auto& nodes = scenario.intervals.begin()->processes;
    REQUIRE(nodes.size() == (inserted ? 3 : 2));
    const auto a = nodes.find(from);
    const auto b = nodes.find(to);
    REQUIRE(a != nodes.end());
    REQUIRE(b != nodes.end());
    const auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    REQUIRE(sm.cables.size() == (inserted ? 2 : 1));
    const auto link = [&](const auto& src, const auto& dst) {
      const auto* out = Scenario::firstOutletOfType(src, Process::PortType::Audio);
      const auto* in = Scenario::firstInletOfType(dst, Process::PortType::Audio);
      REQUIRE(out);
      REQUIRE(in);
      REQUIRE(out->cables().size() == 1);
      REQUIRE(in->cables().size() == 1);
      const auto* cable = out->cables().front().try_find(doc.context());
      REQUIRE(cable);
      CHECK(in->cables().front().try_find(doc.context()) == cable);
      CHECK(cable->source().try_find(doc.context()) == out);
      CHECK(cable->sink().try_find(doc.context()) == in);
      CHECK(cable->type() == type);
      return cable->id();
    };
    if(!inserted)
    {
      const auto id = link(*a, *b);
      CHECK(id == original);
      return nullptr;
    }
    for(auto& node : nodes)
      if(node.id() != from && node.id() != to)
      {
        link(*a, node);
        link(node, *b);
        return &node;
      }
    return nullptr;
  }
};
}

TEST_CASE(
    "A copied layer on a state or snippet on a cable finds its sound after a move",
    "[presets][snippets][files][drop][gui]")
{
  bool onCable{};
  SECTION("layer on a free state") { onCable = false; }
  SECTION("snippet on a cable") { onCable = true; }
  with_setup([&](Setup& s) {
    const auto looper = UuidKey<Process::ProcessModel>::fromString(looper_uuid);
    s.settings.setPresetFiles("Copy");
    const QString kick = s.root + "/first/kick.wav";
    score::test::write_wav(kick, 0.05, 0x11);
    const auto sound = contents(kick);
    const Saved saved{s, onCable ? Content::Scenario : Content::Layer, kick};
    const auto* control = score::test::file_control(*saved.looper);
    REQUIRE(control);
    REQUIRE(score::test::control_string(*control) == "<PROJECT>:kick.wav");
    const auto file = saved.save();
    REQUIRE(file);
    REQUIRE(QDir{saved.folder}.entryList(QDir::Files).size() == 1);
    const QString moved = s.root + "/moved";
    REQUIRE(QDir{}.rename(saved.folder, moved));
    REQUIRE(QFile::remove(kick));
    const QFileInfo content{moved + "/" + QFileInfo{*file}.fileName()};
    REQUIRE(content.suffix() == (onCable ? "scenario" : "layer"));
    const QString expected = moved + "/" + content.completeBaseName() + "/kick.wav";

    const QString decoy = s.root + "/target/kick.wav";
    score::test::write_wav(decoy, 0.05, 0x22);
    const auto other = contents(decoy);
    REQUIRE(other.size() == sound.size());
    REQUIRE(other != sound);
    CableTarget cable;
    OptionalId<Scenario::StateModel> state;
    OptionalId<Process::ProcessModel> pasted;
    const auto checkSound = [&](Process::ProcessModel& p, score::Document& doc) {
      REQUIRE(p.concreteKey() == looper);
      if(!pasted)
        pasted = p.id();
      CHECK(p.id() == *pasted);
      const auto* in = score::test::file_control(p);
      REQUIRE(in);
      const QString path
          = score::locateFilePath(score::test::control_string(*in), doc.context());
      CAPTURE(path.toStdString(), expected.toStdString());
      CHECK(path == expected);
      QFile loaded{path};
      REQUIRE(loaded.open(QIODevice::ReadOnly));
      CHECK(loaded.readAll() == sound);
    };
    const auto check = [&](score::Document& doc) {
      if(onCable)
      {
        auto* p = cable.check(doc, true);
        REQUIRE(p);
        checkSound(*p, doc);
        return;
      }
      auto& scenario = score::test::base_scenario(doc);
      REQUIRE(scenario.intervals.size() == 1);
      auto& itv = *scenario.intervals.begin();
      REQUIRE(state);
      {
        REQUIRE(itv.startState() == *state);
        const auto* start = scenario.findState(*state);
        const auto* end = scenario.findState(itv.endState());
        REQUIRE(start);
        REQUIRE(end);
        CHECK(start->nextInterval() == itv.id());
        CHECK(end->previousInterval() == itv.id());
      }
      REQUIRE(itv.processes.size() == 1);
      checkSound(*itv.processes.begin(), doc);
    };
    auto* target = s.project("target");
    {
      auto& scenario = score::test::base_scenario(*target);
      REQUIRE(scenario.intervals.empty());
      auto* pres
          = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
              *target);
      REQUIRE(pres);
      auto& gv = pres->view().view();
      gv.window()->resize(1400, 900);
      gv.window()->show();
      settle();
      REQUIRE(gv.viewport()->isVisible());
      // Hit the item itself, not the timeline or the node canvas behind it.
      int received{};
      QObject witness;
      const auto watch = [&](auto* item, auto signal) {
        REQUIRE(item);
        QObject::connect(item, signal, &witness, [&] { ++received; });
        const auto at = item->sceneBoundingRect().center();
        if(!onCable)
        {
          gv.centerOn(at);
          settle();
        }
        const auto pos = gv.mapFromScene(at);
        REQUIRE(gv.viewport()->rect().contains(pos));
        REQUIRE(gv.items(pos).contains(item));
        return at;
      };
      QPointF at;
      if(onCable)
      {
        at = watch(
            cable.prepare(*target, *pres, looper), &Dataflow::CableItem::dropReceived);
        cable.check(*target, false);
      }
      else
      {
        Scenario::Command::Macro m{
            new Scenario::Command::CreateStateMacro, target->context()};
        const auto& [t, e, dot] = m.createDot(scenario, {TimeVal::fromMsecs(500), 0.3});
        state = dot.id();
        m.commit();
        settle();
        REQUIRE(!dot.nextInterval());
        Scenario::StateView* view{};
        for(auto* item : gv.scene()->items())
          if(auto* v = qgraphicsitem_cast<Scenario::StateView*>(item);
             v && &v->presenter().model() == &dot)
            view = v;
        at = watch(view, &Scenario::StateView::dropReceived);
      }
      const auto states = scenario.states.size();
      auto& stack = target->commandStack();
      const auto before = stack.currentIndex();
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(content.filePath())});
      const auto pos = gv.mapFromScene(at);
      QDragEnterEvent enter{pos, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(gv.viewport(), &enter);
      QDragMoveEvent move{pos, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(gv.viewport(), &move);
      QDropEvent ev{pos, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(gv.viewport(), &ev);
      score::test::run_events_for(100);
      REQUIRE(received == 1);
      REQUIRE(stack.currentIndex() == before + 1);
      check(*target);
      stack.undo();
      settle();
      REQUIRE(stack.currentIndex() == before);
      REQUIRE(scenario.states.size() == states);
      if(onCable)
        cable.check(*target, false);
      else
      {
        REQUIRE(scenario.intervals.empty());
        REQUIRE(state);
        const auto* start = scenario.findState(*state);
        REQUIRE(start);
        CHECK(!start->nextInterval());
      }
      stack.redo();
      settle();
      REQUIRE(stack.currentIndex() == before + 1);
      check(*target);
    }
    const auto& ctx = s.ctx;
    REQUIRE(ctx.docManager.saveDocument(*target));
    REQUIRE(ctx.docManager.closeDocument(ctx, *target));
    auto* reopened = ctx.docManager.loadFile(ctx, s.root + "/target/project.score");
    REQUIRE(reopened);
    check(*reopened);
  });
}
