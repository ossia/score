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
//     with a message.
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/ShaderProgram.hpp>
#include <Gfx/TexturePort.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QFile>

#include <catch2/catch_test_macros.hpp>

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
      if(!proc)
        SKIP("the Ray Tracing Pipeline process is not built");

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
