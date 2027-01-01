// The Ray Tracing Pipeline process loads a RAW_RAYTRACE_PIPELINE shader: one
// source file with a JSON header, common code and `#pragma stage` sections.
//
// What is pinned here is the path from a file to a node, without rendering:
//   - a `.rt` file is recognised as a ray tracing pipeline;
//   - the process gets "Geometry In" first, then the shader's INPUTS, and one
//     texture outlet per OUTPUTS entry;
//   - the program cache describes the pipeline without baking QShaders, and
//     keeps the source for the renderer;
//   - the node built from it has the same ports as the process, in the same
//     order, since ports are routed by position;
//   - the source survives the JSON and the binary formats;
//   - a source that is not a ray tracing pipeline, or is malformed, is refused
//     with a message;
//   - the editor compiles without blocking, says what is wrong, and its edits
//     are undone and redone with the cables, also from a source that does not
//     load;
//   - presets carry the shader, for this process and the Render Pipeline.
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <Effect/EffectFactory.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Preset.hpp>
#include <Process/PresetHelpers.hpp>
#include <Process/Script/ScriptEditor.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Gfx/ShaderProgram.hpp>
#include <Gfx/TexturePort.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flat_map.hpp>

#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#if !defined(_WIN32)
#include <signal.h>
#endif

namespace
{
const QString raytrace_pipeline_uuid
    = QStringLiteral("d331ecb5-2226-4167-92b6-6008fb7f6fa0");

QString fixture(const char* f)
{
  return QStringLiteral(RT_TEST_FIXTURE_DIR "/") + QString::fromUtf8(f);
}

QString read(const QString& path)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  return QString::fromUtf8(f.readAll());
}

Gfx::ShaderSource rtSource(const QString& text)
{
  return Gfx::ShaderSource{
      Gfx::ShaderSource::ProgramType::RawRaytracePipeline, QString{}, text};
}
}

TEST_CASE("a .rt file is a ray tracing pipeline", "[gfx][raytrace][model]")
{
  CHECK(
      Gfx::shaderFileFamily(fixture("rt-minimal.rt")) == Gfx::ShaderFamily::RawRaytrace);
  CHECK(
      Gfx::shaderFileFamily(fixture("rt-shadow.rt")) == Gfx::ShaderFamily::RawRaytrace);
  // A raster shader is not.
  CHECK(
      Gfx::shaderFileFamily(QStringLiteral(GFX_TEST_CORPUS_DIR "/rr-camera-inlet.fs"))
      == Gfx::ShaderFamily::RawRaster);
}

TEST_CASE(
    "the program cache describes a ray tracing pipeline and keeps its source",
    "[gfx][raytrace][model]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    const QString text = read(fixture("rt-minimal.rt"));
    const auto& [processed, error] = Gfx::ProgramCache::instance().get(rtSource(text));
    INFO(error.toStdString());
    REQUIRE(processed);
    CHECK(processed->type == Gfx::ShaderSource::ProgramType::RawRaytracePipeline);
    CHECK(processed->descriptor.mode == isf::descriptor::RawRaytrace);
    CHECK(processed->vertex.isEmpty());
    // No include in this fixture: the source is kept as written.
    CHECK(processed->fragment == text);

    const auto& rt = processed->descriptor.raytrace;
    CHECK(rt.miss.size() == 1);
    CHECK(rt.hit_groups.size() == 1);
    CHECK(rt.ray_types.size() == 1);
    // raygen, miss, closest-hit.
    CHECK(rt.stages.size() == 3);

    // Not a ray tracing pipeline: refused, with a message.
    {
      const auto& [p, e] = Gfx::ProgramCache::instance().get(
          rtSource(read(QStringLiteral(GFX_TEST_CORPUS_DIR "/rr-camera-inlet.fs"))));
      CHECK_FALSE(p);
      CHECK_FALSE(e.isEmpty());
    }
    // Malformed: a hit group naming a stage that does not exist.
    {
      QString broken = text;
      broken.replace("\"CLOSEST_HIT\": \"bary\"", "\"CLOSEST_HIT\": \"nope\"");
      REQUIRE(broken != text);
      const auto& [p, e] = Gfx::ProgramCache::instance().get(rtSource(broken));
      CHECK_FALSE(p);
      INFO(e.toStdString());
      CHECK(e.contains("nope"));
    }
  });
}

TEST_CASE(
    "the Ray Tracing Pipeline process and its node agree on their ports",
    "[gfx][raytrace][model]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);

    for(const char* file : {"rt-minimal.rt", "rt-shadow.rt"})
    {
      INFO(file);
      auto* proc = score::test::add_process(*doc, raytrace_pipeline_uuid, fixture(file));
      REQUIRE(proc);

      const auto& inlets = proc->inlets();
      const auto& outlets = proc->outlets();
      REQUIRE(inlets.size() >= 1);
      CHECK(inlets.front()->name() == "Geometry In");
      CHECK(qobject_cast<const Gfx::GeometryInlet*>(inlets.front()));
      REQUIRE(outlets.size() >= 1);
      for(const auto* out : outlets)
        CHECK(qobject_cast<const Gfx::TextureOutlet*>(out));

      const QString text = read(fixture(file));
      const auto& [processed, error] = Gfx::ProgramCache::instance().get(rtSource(text));
      INFO(error.toStdString());
      REQUIRE(processed);

      {
        const auto& [fromFile, e]
            = Gfx::ProgramCache::instance().get(rtSource(text), fixture(file));
        REQUIRE(fromFile);
        CHECK(fromFile->file == fixture(file));
        // Without an origin there is no file to look next to.
        CHECK(processed->file.isEmpty());
      }

      score::gfx::ISFNode node{
          processed->descriptor, processed->vertex, processed->fragment};
      CHECK(node.input.size() == inlets.size());
      CHECK(node.output.size() == outlets.size());
      REQUIRE(!node.input.empty());
      CHECK(node.input.front()->type == score::gfx::Types::Geometry);
      // A ray tracing pipeline has no depth attachment.
      CHECK_FALSE(node.requiresDepth);

      // The source survives both formats.
      auto& pl = doc->context().app.interfaces<Process::ProcessFactoryList>();
      {
        JSONReader reader;
        reader.readFrom(*proc);
        rapidjson::Document json = readJson(reader.toByteArray());
        REQUIRE(json.HasMember("Source"));
        // The file the shader came from travels with it: the renderer looks
        // for precompiled SPIR-V next to it.
        REQUIRE(json.HasMember("File"));
        CHECK(QString::fromUtf8(json["File"].GetString()) == fixture(file));
        JSONObject::Deserializer des{json};
        std::unique_ptr<Process::ProcessModel> loaded{
            deserialize_interface(pl, des, doc->context(), &doc->model())};
        REQUIRE(loaded);
        CHECK(loaded->inlets().size() == inlets.size());
        CHECK(loaded->outlets().size() == outlets.size());
        for(std::size_t i = 0; i < inlets.size() && i < loaded->inlets().size(); i++)
          CHECK(loaded->inlets()[i]->id() == inlets[i]->id());
      }
      {
        const QByteArray bytes = score::marshall<DataStream>(*proc);
        std::unique_ptr<Process::ProcessModel> binary{deserialize_interface(
            pl, DataStream::Deserializer{bytes}, doc->context(), &doc->model())};
        REQUIRE(binary);
        CHECK(binary->inlets().size() == inlets.size());
        CHECK(binary->outlets().size() == outlets.size());
      }
    }
  });
}

namespace
{
const QString render_pipeline_uuid = QStringLiteral("dbfc2101-40d7-4807-8804-571e88992e7e");

//! What the stages are compiled with: `glslang`, or nothing if it is empty.
struct Compiler
{
  ossia::flat_map<const char*, QByteArray> saved;
  explicit Compiler(const QByteArray& glslang)
  {
    for(const char* name : {"SCORE_GLSLANG", "VULKAN_SDK", "PATH"})
      if(qEnvironmentVariableIsSet(name))
        saved[name] = qgetenv(name);
    qunsetenv("VULKAN_SDK");
    qputenv("PATH", "/nonexistent");
    if(glslang.isEmpty())
      qunsetenv("SCORE_GLSLANG");
    else
      qputenv("SCORE_GLSLANG", glslang);
  }
  ~Compiler()
  {
    qunsetenv("SCORE_GLSLANG");
    for(const auto& [name, value] : saved)
      qputenv(name, value);
  }
};

//! The script editor of a process, with its "Compile" button.
struct Editor
{
  std::unique_ptr<Process::ScriptDialog> dialog;

  Editor(Process::ProcessModel& proc, const score::DocumentContext& ctx)
  {
    auto* factory
        = ctx.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(proc);
    REQUIRE(factory);
    dialog.reset(dynamic_cast<Process::ScriptDialog*>(
        factory->makeScriptUI(proc, ctx, nullptr)));
    REQUIRE(dialog);
  }

  void press(const QString& text)
  {
    dialog->setText(text);
    auto* box = dialog->findChild<QDialogButtonBox*>();
    REQUIRE(box);
    box->button(QDialogButtonBox::Ok)->click();
  }

  QString log() const
  {
    for(auto* edit : dialog->findChildren<QPlainTextEdit*>())
      if(edit->isReadOnly())
        return edit->toPlainText();
    return {};
  }
  bool compiling() const { return log() == QStringLiteral("Compiling..."); }

  void compile(const QString& text)
  {
    press(text);
    REQUIRE(score::test::wait_until([this] { return !compiling(); }, 60000));
  }
};

QString source(const Process::ProcessModel& proc)
{
  return proc.property("source").toString();
}

template <typename Ports>
std::vector<QString> names(const Ports& ports)
{
  std::vector<QString> v;
  for(auto* p : ports)
    v.push_back(p->name());
  return v;
}

template <typename Ports>
auto* port(const Ports& ports, const char* name)
{
  auto it = ossia::find_if(ports, [&](auto* p) { return p->name() == name; });
  REQUIRE(it != ports.end());
  return *it;
}

//! `text` with a control more in front of its INPUTS.
QString withBias(QString text)
{
  const QString before = text;
  text.replace(
      "\"INPUTS\": [", "\"INPUTS\": [ { \"NAME\": \"bias\", \"TYPE\": \"float\" },");
  REQUIRE(text != before);
  return text;
}

QString broken(QString text)
{
  const QString before = text;
  text.replace("\"CLOSEST_HIT\": \"shade\"", "\"CLOSEST_HIT\": \"nope\"");
  REQUIRE(text != before);
  return text;
}

//! Two ray tracing processes, a picture of the first in an input of the second.
struct Cabled
{
  score::Document& doc;
  Process::ProcessModel* from{};
  Process::ProcessModel* to{};
  Id<Process::Cable> cable{};

  explicit Cabled(score::Document& d, QString (*edit)(QString) = nullptr)
      : doc{d}
  {
    from = score::test::add_process(doc, raytrace_pipeline_uuid, fixture("rt-minimal.rt"));
    to = score::test::add_process(doc, raytrace_pipeline_uuid, fixture("rt-shadow.rt"));
    if(!from || !to)
      return;
    if(edit)
      REQUIRE(to->setProperty("source", edit(source(*to))));
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    cable = getStrongId(sm.cables);
    CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
        sm, cable, Process::CableType::ImmediateGlutton, *from->outlets().front(),
        *port(to->inlets(), "envMap")});
  }

  //! The cable is there, and goes to the port it was put on.
  void check() const
  {
    auto& ctx = doc.context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    auto it = sm.cables.find(cable);
    REQUIRE(it != sm.cables.end());
    const auto* envMap = port(to->inlets(), "envMap");
    CHECK(it->source().try_find(ctx) == from->outlets().front());
    CHECK(it->sink().try_find(ctx) == envMap);
    CHECK(envMap->cables().size() == 1);
    CHECK(from->outlets().front()->cables().size() == 1);
  }
};
}

TEST_CASE(
    "an edit of a ray tracing shader is undone and redone with its cables",
    "[gfx][raytrace][model][command]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const Compiler none{{}};
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Cabled c{*doc};
    if(!c.to)
      SKIP("the Ray Tracing Pipeline process is not built");
    c.check();

    const QString original = source(*c.to);
    const auto before = names(c.to->inlets());
    Editor editor{*c.to, doc->context()};

    // Nothing to compile with: accepted, and said.
    const QString edited = withBias(original);
    editor.compile(edited);
    INFO(editor.log().toStdString());
    CHECK_FALSE(editor.log().isEmpty());
    CHECK(source(*c.to) == edited);
    const auto after = names(c.to->inlets());
    CHECK(after.size() == before.size() + 1);
    CHECK(ossia::contains(after, "bias"));
    c.check();

    auto& stack = doc->commandStack();
    stack.undo();
    CHECK(source(*c.to) == original);
    CHECK(editor.dialog->text() == original);
    CHECK(names(c.to->inlets()) == before);
    c.check();

    stack.redo();
    CHECK(source(*c.to) == edited);
    CHECK(names(c.to->inlets()) == after);
    c.check();

    // What does not parse is refused, with the parser's message.
    editor.compile(broken(edited));
    CHECK(editor.log().contains("nope"));
    CHECK(source(*c.to) == edited);
    CHECK(names(c.to->inlets()) == after);
  });
}

TEST_CASE(
    "undoing back to a ray tracing shader that does not load keeps the ports there are",
    "[gfx][raytrace][model][command]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const Compiler none{{}};
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Cabled c{*doc};
    if(!c.to)
      SKIP("the Ray Tracing Pipeline process is not built");

    const QString good = source(*c.to);
    const QString bad = broken(good);
    const auto before = names(c.to->inlets());
    // Such a source comes with a score saved by another version.
    REQUIRE(c.to->setProperty("source", bad));
    REQUIRE(source(*c.to) == bad);
    REQUIRE(names(c.to->inlets()) == before);

    auto& stack = doc->commandStack();
    SECTION("an edit")
    {
      Editor editor{*c.to, doc->context()};
      editor.compile(withBias(good));
    }
    SECTION("a preset")
    {
      auto* other = score::test::add_process(
          *doc, raytrace_pipeline_uuid, fixture("rt-shadow.rt"));
      REQUIRE(other);
      REQUIRE(other->setProperty("source", withBias(good)));
      const Process::ProcessModel& target = *c.to;
      auto& factories
          = doc->context().app.interfaces<Process::LoadPresetCommandFactoryList>();
      auto* cmd = factories.make(
          &Process::LoadPresetCommandFactory::make, target, other->savePreset(),
          doc->context());
      REQUIRE(cmd);
      CommandDispatcher<>{doc->context().commandStack}.submit(cmd);
    }
    const auto after = names(c.to->inlets());
    REQUIRE(after.size() == before.size() + 1);
    c.check();

    stack.undo();
    CHECK(source(*c.to) == bad);
    CHECK(names(c.to->inlets()) == after);
    c.check();

    stack.redo();
    CHECK(source(*c.to) == withBias(good));
    CHECK(names(c.to->inlets()) == after);
    c.check();
  });
}

namespace
{
const QString env_map = QStringLiteral("{ \"NAME\": \"envMap\", \"TYPE\": \"image\" }");
const QString other_map
    = QStringLiteral("{ \"NAME\": \"otherMap\", \"TYPE\": \"image\" }");

QString withTwoMaps(QString text)
{
  const QString before = text;
  text.replace(env_map, env_map + ", " + other_map);
  REQUIRE(text != before);
  return text;
}

QString withMapsExchanged(QString text)
{
  const QString before = text;
  text.replace(env_map + ", " + other_map, other_map + ", " + env_map);
  REQUIRE(text != before);
  return text;
}
}

TEST_CASE(
    "undoing the repair of a shader that also exchanged two inputs keeps the cables on them",
    "[gfx][raytrace][model][command]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const Compiler none{{}};
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    Cabled c{*doc, withTwoMaps};
    if(!c.to)
      SKIP("the Ray Tracing Pipeline process is not built");
    c.check();

    const QString good = source(*c.to);
    const QString bad = broken(good);
    REQUIRE(c.to->setProperty("source", bad));
    c.check();

    // The repaired source has as many ports, two of them in another order.
    const QString repaired = withMapsExchanged(good);
    Editor editor{*c.to, doc->context()};
    editor.compile(repaired);
    REQUIRE(source(*c.to) == repaired);
    const auto after = names(c.to->inlets());
    c.check();

    // The source that does not load comes back, and the ports stay.
    doc->commandStack().undo();
    CHECK(source(*c.to) == bad);
    CHECK(names(c.to->inlets()) == after);
    c.check();
    CHECK(port(c.to->inlets(), "otherMap")->cables().empty());

    doc->commandStack().redo();
    CHECK(source(*c.to) == repaired);
    c.check();
  });
}

TEST_CASE(
    "a saved ray tracing shader that does not load is kept",
    "[gfx][raytrace][model]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    QTemporaryDir dir;
    const QString text = broken(read(fixture("rt-shadow.rt")));
    score::test::write_file(dir.filePath("broken.rt"), text.toUtf8());
    auto* proc
        = score::test::add_process(*doc, raytrace_pipeline_uuid, dir.filePath("broken.rt"));
    if(!proc)
      SKIP("the Ray Tracing Pipeline process is not built");
    REQUIRE(source(*proc) == text);

    auto& pl = doc->context().app.interfaces<Process::ProcessFactoryList>();
    JSONReader reader;
    reader.readFrom(*proc);
    rapidjson::Document json = readJson(reader.toByteArray());
    JSONObject::Deserializer des{json};
    std::unique_ptr<Process::ProcessModel> loaded{
        deserialize_interface(pl, des, doc->context(), &doc->model())};
    REQUIRE(loaded);
    CHECK(source(*loaded) == text);

    const QByteArray bytes = score::marshall<DataStream>(*proc);
    std::unique_ptr<Process::ProcessModel> binary{deserialize_interface(
        pl, DataStream::Deserializer{bytes}, doc->context(), &doc->model())};
    REQUIRE(binary);
    CHECK(source(*binary) == text);
  });
}

TEST_CASE(
    "a preset of a ray tracing process carries its shader", "[gfx][raytrace][model][presets]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* saved
        = score::test::add_process(*doc, raytrace_pipeline_uuid, fixture("rt-shadow.rt"));
    if(!saved)
      SKIP("the Ray Tracing Pipeline process is not built");
    auto* exposure
        = qobject_cast<Process::ControlInlet*>(port(saved->inlets(), "exposure"));
    REQUIRE(exposure);
    exposure->setValue(3.f);
    const Process::ProcessModel& from = *saved;
    const Process::Preset preset = from.savePreset();
    CHECK_FALSE(from.presetChangesPorts(preset));

    auto* other = score::test::add_process(*doc, raytrace_pipeline_uuid, {});
    REQUIRE(other);
    Process::ProcessModel& to = *other;
    REQUIRE(source(to) != source(from));
    CHECK(to.presetChangesPorts(preset));
    to.loadPreset(preset);
    CHECK(source(to) == source(from));
    CHECK(names(to.inlets()) == names(from.inlets()));
    CHECK(names(to.outlets()) == names(from.outlets()));
    auto* control = qobject_cast<Process::ControlInlet*>(port(to.inlets(), "exposure"));
    REQUIRE(control);
    CHECK(ossia::convert<float>(control->value()) == 3.f);
    // The same shader, from the same file.
    CHECK_FALSE(to.presetChangesPorts(preset));

    // The same shader again keeps the ports and changes the controls.
    control->setValue(1.f);
    to.loadPreset(preset);
    CHECK(port(to.inlets(), "exposure") == control);
    CHECK(ossia::convert<float>(control->value()) == 3.f);
  });
}

TEST_CASE(
    "a preset of a render pipeline carries its shaders", "[gfx][model][presets]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* saved = score::test::add_process(
        *doc, render_pipeline_uuid, QStringLiteral(GFX_TEST_CORPUS_DIR "/rr-camera-inlet.fs"));
    if(!saved)
      SKIP("the Render Pipeline process is not built");
    const Process::ProcessModel& from = *saved;
    const Process::Preset preset = from.savePreset();

    auto* other = score::test::add_process(*doc, render_pipeline_uuid, {});
    REQUIRE(other);
    Process::ProcessModel& to = *other;

    // A preset of the controls alone.
    {
      auto* bright = qobject_cast<Process::ControlInlet*>(port(to.inlets(), "bright"));
      REQUIRE(bright);
      Process::Preset controls = preset;
      bright->setValue(0.5f);
      JSONReader r;
      Process::saveFixedControls(r, to);
      controls.data = r.toByteArray();
      bright->setValue(0.f);
      CHECK_FALSE(to.presetChangesPorts(controls));
      to.loadPreset(controls);
      CHECK(ossia::convert<float>(bright->value()) == 0.5f);
    }

    CHECK(to.presetChangesPorts(preset));
    to.loadPreset(preset);
    CHECK(to.property("fragment") == from.property("fragment"));
    CHECK(to.property("vertex") == from.property("vertex"));
    CHECK(names(to.inlets()) == names(from.inlets()));
    CHECK_FALSE(to.presetChangesPorts(preset));
  });
}

TEST_CASE(
    "the editor says that ray tracing needs Vulkan", "[gfx][raytrace][model][editor]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const Compiler none{{}};
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* proc
        = score::test::add_process(*doc, raytrace_pipeline_uuid, fixture("rt-shadow.rt"));
    if(!proc)
      SKIP("the Ray Tracing Pipeline process is not built");
    auto& settings = app.settings<Gfx::Settings::Model>();
    const QString previous = settings.getGraphicsApi();

    Editor editor{*proc, doc->context()};
    const QString text = source(*proc);
    settings.setGraphicsApi(QStringLiteral("OpenGL"));
    editor.compile(text + "\n");
    const QString onGL = editor.log();
    settings.setGraphicsApi(QStringLiteral("Vulkan"));
    const bool vulkan
        = Gfx::Settings::graphicsApiForCurrentApplication() == score::gfx::Vulkan;
    editor.compile(text + "\n\n");
    const QString onVulkan = editor.log();
    settings.setGraphicsApi(previous);

    CHECK(onGL.contains("Vulkan graphics API"));
    if(vulkan)
      CHECK_FALSE(onVulkan.contains("Vulkan graphics API"));
  });
}

TEST_CASE(
    "what is typed while a ray tracing shader compiles stays in the editor",
    "[gfx][raytrace][model][editor]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const Compiler none{{}};
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* proc
        = score::test::add_process(*doc, raytrace_pipeline_uuid, fixture("rt-shadow.rt"));
    if(!proc)
      SKIP("the Ray Tracing Pipeline process is not built");

    const QString first = withBias(source(*proc));
    const QString second = first + "\n// more";
    Editor editor{*proc, doc->context()};
    editor.press(first);
    editor.dialog->setText(second);
    REQUIRE(score::test::wait_until([&] { return source(*proc) == first; }, 60000));
    CHECK(editor.dialog->text() == second);

    // The editor closed before the answer: the edit is applied all the same.
    editor.press(second);
    editor.dialog.reset();
    CHECK(score::test::wait_until([&] { return source(*proc) == second; }, 60000));
  });
}

TEST_CASE(
    "a compilation that ends after the source was replaced does not replace it again",
    "[gfx][raytrace][model][editor]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const Compiler none{{}};
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* proc
        = score::test::add_process(*doc, raytrace_pipeline_uuid, fixture("rt-shadow.rt"));
    if(!proc)
      SKIP("the Ray Tracing Pipeline process is not built");

    const QString original = source(*proc);
    const QString newer = original + "\n// newer";
    const auto commands = doc->commandStack().size();
    Editor editor{*proc, doc->context()};
    editor.press(withBias(original));
    // As a preset loaded meanwhile. The answer comes through the event loop:
    // not before this.
    REQUIRE(editor.compiling());
    REQUIRE(proc->setProperty("source", newer));
    REQUIRE(score::test::wait_until([&] { return !editor.compiling(); }, 60000));
    CHECK(source(*proc) == newer);
    CHECK(doc->commandStack().size() == commands);
  });
}

#if !defined(_WIN32)
TEST_CASE(
    "the interface runs while a ray tracing shader compiles",
    "[gfx][raytrace][model][editor]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* proc
        = score::test::add_process(*doc, raytrace_pipeline_uuid, fixture("rt-minimal.rt"));
    if(!proc)
      SKIP("the Ray Tracing Pipeline process is not built");

    // A compiler that refuses every stage, once it is let go.
    QTemporaryDir dir;
    const QString glslang = dir.filePath("glslang");
    const QString held = dir.filePath("held");
    score::test::write_file(
        glslang, QStringLiteral(
                     "#!/bin/sh\nif [ \"$1\" = \"--version\" ]; then\n"
                     "  echo \"Glslang Version: 11:0.0.slow\"\n  exit 0\nfi\n"
                     ": > \"%1/run.$$\"\n"
                     "while [ -e '%2' ]; do /bin/sleep 0.05; done\n"
                     "echo \"ERROR: not today\"\nexit 1\n")
                     .arg(dir.path(), held)
                     .toUtf8());
    REQUIRE(QFile::setPermissions(
        glslang, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    const Compiler slow{glslang.toUtf8()};

    const QString original = source(*proc);
    Editor editor{*proc, doc->context()};
    // The compilers that run: each leaves its process id.
    const auto running = [&] {
      int count = 0;
      for(const auto& name : QDir{dir.path()}.entryList({"run.*"}))
        count += ::kill(name.mid(4).toInt(), 0) == 0;
      return count;
    };
    const auto runsOrAnswered = [&] { return running() > 0 || !editor.compiling(); };
    score::test::write_file(held, "");
    editor.press(original + "\n");
    REQUIRE(score::test::wait_until(runsOrAnswered, 60000));
    if(editor.log().contains("no ray tracing support"))
      SKIP("this build has no ray tracing");
    // Back from the button, with the compiler still running.
    CHECK(editor.compiling());
    REQUIRE(QFile::remove(held));
    REQUIRE(score::test::wait_until([&] { return !editor.compiling(); }, 60000));
    CHECK(editor.log().contains("not today"));
    CHECK(source(*proc) == original);

    // The source as it was, compiled again: the answer about the edit does not
    // come any more.
    score::test::write_file(held, "");
    editor.press(original + "\n");
    REQUIRE(score::test::wait_until([&] { return running() > 0; }, 60000));
    editor.press(original);
    // Nobody lets the compiler go: it is stopped.
    REQUIRE(score::test::wait_until([&] { return running() == 0; }, 20000));
    REQUIRE(QFile::remove(held));
    // The answer would have come before that of a compilation started only now.
    auto* other
        = score::test::add_process(*doc, raytrace_pipeline_uuid, fixture("rt-minimal.rt"));
    REQUIRE(other);
    REQUIRE(other != proc);
    Editor later{*other, doc->context()};
    later.compile(original + "\n");
    CHECK(later.log().contains("not today"));
    CHECK(editor.log().isEmpty());
    CHECK(source(*proc) == original);
  });
}
#endif
