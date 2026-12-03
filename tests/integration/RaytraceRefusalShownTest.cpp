// A Ray Tracing Pipeline needs Vulkan, and OpenGL is the default graphics API:
// played with it, the process renders nothing. The reason comes back from the
// render node to the process: to its script editor, and under the black preview
// of its outlet in the inspector.
//
// No ray tracing GPU is needed, only a display with OpenGL.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <Effect/EffectFactory.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Process.hpp>
#include <Process/Script/ScriptEditor.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Gfx/TexturePort.hpp>
#include <Gfx/Widgets/TexturePreview.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <Transport/TransportInterface.hpp>

#include <core/document/Document.hpp>

#include <QLabel>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QPlainTextEdit>

#include <catch2/catch_test_macros.hpp>

namespace
{
bool hasOpenGL()
{
  QOffscreenSurface surface;
  surface.create();
  QOpenGLContext context;
  return context.create() && context.makeCurrent(&surface);
}
}

TEST_CASE(
    "a ray tracing process played with OpenGL says why it renders nothing",
    "[integration][gfx][raytrace][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!hasOpenGL())
      SKIP("no OpenGL context on this display");
    auto& settings = ctx.settings<Gfx::Settings::Model>();
    const QString api = settings.getGraphicsApi();
    settings.setGraphicsApi(QStringLiteral("OpenGL"));

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(
        *doc, QStringLiteral("d331ecb5-2226-4167-92b6-6008fb7f6fa0"), {});
    if(!proc)
      SKIP("the Ray Tracing Pipeline process is not built");
    REQUIRE(!proc->outlets().empty());
    auto* outlet = qobject_cast<Gfx::TextureOutlet*>(proc->outlets().front());
    REQUIRE(outlet);
    CHECK(outlet->nodeError.isEmpty());

    auto& dc = doc->context();
    auto* layers = dc.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(*proc);
    REQUIRE(layers);
    std::unique_ptr<QWidget> editor{layers->makeScriptUI(*proc, dc, nullptr)};
    REQUIRE(editor);
    QPlainTextEdit* log{};
    for(auto* edit : editor->findChildren<QPlainTextEdit*>())
      if(edit->isReadOnly())
        log = edit;
    REQUIRE(log);
    int logged = 0;
    QObject::connect(log, &QPlainTextEdit::textChanged, log, [&] { logged++; });

    // The preview of the outlet, as the inspector has it.
    QWidget inspector;
    auto* layout = new Inspector::Layout{&inspector};
    auto* ports = dc.app.interfaces<Process::PortFactoryList>().get(outlet->concreteKey());
    REQUIRE(ports);
    ports->setupOutletInspector(*outlet, dc, &inspector, *layout, &inspector);
    const auto shownInInspector = [&] {
      for(auto* label : inspector.findChildren<QLabel*>())
        if(!label->isHidden() && label->text() == outlet->nodeError)
          return true;
      return false;
    };

    // Makes the node render whether or not the window system shows a widget.
    Gfx::TexturePreview preview;
    preview.attach(
        &dc.plugin<Gfx::DocumentPlugin>().context, outlet->graphicsPort(), QSize{64, 64});
    const auto pull = [&] {
      preview.setProducer(outlet->graphicsPort());
      preview.image();
    };

    auto* execution = dc.findPlugin<Execution::DocumentPlugin>();
    REQUIRE(execution);
    auto& transport = execution->executionController().transport();
    transport.requestPlay();
    REQUIRE(score::test::wait_until([&] {
      pull();
      return !outlet->nodeError.isEmpty();
    }, 20000));
    INFO(outlet->nodeError.toStdString());
    // The reason depends on the build: ray tracing may not be there at all.
    CHECK((
        outlet->nodeError.contains("need the Vulkan backend")
        || outlet->nodeError.contains("no ray tracing support")));
    CHECK(log->toPlainText() == outlet->nodeError);
    CHECK(score::test::wait_until(shownInInspector));

    // Said once, however many frames go by.
    const int said = logged;
    for(int i = 0; i < 20; i++)
    {
      pull();
      score::test::run_events_for(20);
    }
    CHECK(logged == said);

    // An editor opened now says it too.
    {
      std::unique_ptr<QWidget> late{layers->makeScriptUI(*proc, dc, nullptr)};
      REQUIRE(late);
      bool shown = false;
      for(auto* edit : late->findChildren<QPlainTextEdit*>())
        shown = shown || edit->toPlainText() == outlet->nodeError;
      CHECK(shown);
    }

    // Stopped: nothing runs, nothing is refused.
    transport.requestStop();
    CHECK(score::test::wait_until([&] { return outlet->nodeError.isEmpty(); }));
    editor.reset();
    settings.setGraphicsApi(api);
  });
}
