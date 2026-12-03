// The Ray Reconstruction (DLSS) process, without rendering:
//   - its inlets are the node's inputs, in the node's order, since ports are
//     routed by position: the eight cables, then the "Projection" and "Reset"
//     controls;
//   - it has one texture outlet;
//   - it survives the JSON and the binary formats with the same ports;
//   - a document saved before the controls existed gets them when loaded.
// (The node's side of the ports is in GfxRayReconstructionPassthrough.cpp: the
// node is not exported by its plug-in, and only the node's header is used
// here.)
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Gfx/TexturePort.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <Threedim/RayReconstruction/RayReconstructionNode.hpp>

#include <catch2/catch_test_macros.hpp>

namespace
{
const QString ray_reconstruction_uuid
    = QStringLiteral("5d1c6c0b-3a0e-4f0e-9a55-2f9f1d2b7c41");

using Node = score::gfx::RayReconstructionNode;

void checkPorts(const Process::ProcessModel& proc)
{
  const auto& inlets = proc.inlets();
  REQUIRE(inlets.size() == std::size_t(Node::InputCount));
  for(int i = 0; i < int(Node::inputNames.size()); i++)
  {
    INFO(i);
    CHECK(qobject_cast<const Gfx::TextureInlet*>(inlets[i]));
    CHECK(inlets[i]->name() == Node::inputNames[i]);
    CHECK(inlets[i]->id().val() == i);
  }
  const auto* projection
      = qobject_cast<const Process::ComboBox*>(inlets[Node::ProjectionControl]);
  REQUIRE(projection);
  CHECK(projection->id().val() == int(Node::ProjectionControl));
  CHECK(projection->alternatives.size() == 3);
  const auto* reset
      = qobject_cast<const Process::ImpulseButton*>(inlets[Node::ResetControl]);
  REQUIRE(reset);
  CHECK(reset->id().val() == int(Node::ResetControl));

  REQUIRE(proc.outlets().size() == 1);
  CHECK(qobject_cast<const Gfx::TextureOutlet*>(proc.outlets().front()));
}
}

TEST_CASE(
    "the Ray Reconstruction process and its node agree on their ports",
    "[gfx][ray_reconstruction][model]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, ray_reconstruction_uuid, QString{});
    if(!proc)
      SKIP("the Ray Reconstruction process is not built");

    checkPorts(*proc);

    auto& pl = doc->context().app.interfaces<Process::ProcessFactoryList>();

    // JSON.
    JSONReader reader;
    reader.readFrom(*proc);
    const QByteArray saved = reader.toByteArray();
    {
      rapidjson::Document json = readJson(saved);
      JSONObject::Deserializer des{json};
      std::unique_ptr<Process::ProcessModel> loaded{
          deserialize_interface(pl, des, doc->context(), &doc->model())};
      REQUIRE(loaded);
      checkPorts(*loaded);
      for(std::size_t i = 0; i < proc->inlets().size(); i++)
        CHECK(loaded->inlets()[i]->id() == proc->inlets()[i]->id());
    }

    // Binary.
    {
      const QByteArray bytes = score::marshall<DataStream>(*proc);
      std::unique_ptr<Process::ProcessModel> binary{deserialize_interface(
          pl, DataStream::Deserializer{bytes}, doc->context(), &doc->model())};
      REQUIRE(binary);
      checkPorts(*binary);
    }

    // A document saved before the controls existed: the eight cables only.
    {
      rapidjson::Document json = readJson(saved);
      REQUIRE(json.HasMember("Inlets"));
      auto& inlets = json["Inlets"];
      REQUIRE(inlets.IsArray());
      REQUIRE(inlets.Size() == rapidjson::SizeType(Node::InputCount));
      while(inlets.Size() > rapidjson::SizeType(Node::inputNames.size()))
        inlets.PopBack();
      JSONObject::Deserializer des{json};
      std::unique_ptr<Process::ProcessModel> old{
          deserialize_interface(pl, des, doc->context(), &doc->model())};
      REQUIRE(old);
      checkPorts(*old);
    }
  });
}
