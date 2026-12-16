// Documents saved when Switch had the outlets [Unmatched, cases...] and no
// Mode, or Matched and Index and a Mode control but no Send, loaded with the
// current object: each cable stays on the outlet it was on and each control
// keeps its value, in JSON and in the binary format.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <Avnd/Factories.hpp>
#include <AvndProcesses/Switch.hpp>
#include <Crousti/Executor.hpp>
#include <Crousti/ProcessModel.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

namespace
{
const QString switch_uuid = QStringLiteral("51083c8f-aea0-4617-b026-34fd2793c818");

//! Switch as it was saved before Mode, Matched and Index.
struct OldSwitch
{
  halp_meta(name, "Switch")
  halp_meta(c_name, "avnd_switch")
  halp_meta(category, "Control/Mappings")
  halp_meta(author, "ossia score")
  halp_meta(uuid, "51083c8f-aea0-4617-b026-34fd2793c818")

  struct
  {
    decltype(ao::Switch::inputs.input) input;
    struct : halp::string_list<"Cases">
    {
      static std::function<void(OldSwitch&, const halp::string_list_value&)>
      on_controller_interaction()
      {
        return [](OldSwitch& self, const halp::string_list_value& rows) {
          self.outputs.cases.set_rows(rows);
        };
      }
    } cases;
  } inputs;

  struct
  {
    decltype(ao::Switch::outputs.unmatched) unmatched;
    halp::keyed_dynamic_port<ao::Switch::case_port> cases;
  } outputs;

  using tick = ossia::token_request;
  void operator()(const tick&) { }
};

//! Switch as it was saved with Mode, Matched and Index, before Send.
struct ModeSwitch
{
  halp_meta(name, "Switch")
  halp_meta(c_name, "avnd_switch")
  halp_meta(category, "Control/Mappings")
  halp_meta(author, "ossia score")
  halp_meta(uuid, "51083c8f-aea0-4617-b026-34fd2793c818")

  struct
  {
    decltype(ao::Switch::inputs.input) input;
    struct : halp::string_list<"Cases">
    {
      static std::function<void(ModeSwitch&, const halp::string_list_value&)>
      on_controller_interaction()
      {
        return [](ModeSwitch& self, const halp::string_list_value& rows) {
          self.outputs.cases.set_rows(rows);
        };
      }
    } cases;
    struct : halp::combobox_t<"Mode", ao::Switch::Mode>
    {
      struct range
      {
        std::string_view values[2]{"By value", "By index"};
        ao::Switch::Mode init{ao::Switch::ByValue};
      };
    } mode;
  } inputs;

  struct
  {
    decltype(ao::Switch::outputs.matched) matched;
    decltype(ao::Switch::outputs.unmatched) unmatched;
    decltype(ao::Switch::outputs.index) index;
    halp::keyed_dynamic_port<ao::Switch::case_port> cases;
  } outputs;

  using tick = ossia::token_request;
  void operator()(const tick&) { }
};

ossia::value rows(std::initializer_list<std::pair<int, std::string>> entries)
{
  std::vector<ossia::value> result;
  for(const auto& [key, text] : entries)
    result.emplace_back(std::vector<ossia::value>{key, text});
  return result;
}

QStringList warnings;
void collect(QtMsgType type, const QMessageLogContext&, const QString& msg)
{
  if(type == QtWarningMsg)
    warnings.push_back(msg);
}

Process::Outlet* outlet_named(Process::ProcessModel& p, const QString& name)
{
  for(auto* out : p.outlets())
    if(out->name() == name)
      return out;
  return nullptr;
}
}

TEST_CASE(
    "A Switch saved before Matched and Index keeps its cables on their outlets",
    "[avnd][switch][upgrade]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto& itv = score::test::base_interval(*doc);

    auto* other = score::test::add_process(*doc, switch_uuid, {});
    REQUIRE(other);
    REQUIRE(other->outlets().size() == 3);

    auto* old = new oscr::ProcessModel<OldSwitch>{
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{7777}, dctx, &itv};
    itv.processes.add(old);
    REQUIRE(old->inlets().size() == 2);
    auto* cases = qobject_cast<Process::ControlInlet*>(old->inlets()[1]);
    REQUIRE(cases);
    const auto saved_rows = rows({{10000, "a"}, {10001, "[0.0625, 1]"}, {10002, ""}});
    cases->setValue(saved_rows);
    REQUIRE(old->outlets().size() == 4);
    CHECK(old->outlets()[0]->name() == "Unmatched");
    CHECK(old->outlets()[2]->name() == "[0.0625, 1]");
    CHECK(old->outlets()[3]->name() == "Case 2");

    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto cable = [&](int id, Process::Outlet& from, Process::Inlet& to) {
      CommandDispatcher<>{dctx.commandStack}.submit<Dataflow::CreateCable>(
          model, Id<Process::Cable>{id}, Process::CableType::ImmediateGlutton, from, to);
    };
    cable(1, *old->outlets()[0], *other->inlets()[0]);
    cable(2, *old->outlets()[2], *other->inlets()[0]);
    cable(3, *old->outlets()[3], *other->inlets()[0]);
    cable(4, *other->outlets()[0], *old->inlets()[0]);
    REQUIRE(model.cables.size() == 4);

    const std::pair<int, QString> expected[]
        = {{1, "Unmatched"}, {2, "[0.0625, 1]"}, {3, "Case 2"}};

    for(auto reload : {&score::test::reload_via_json, &score::test::reload_via_bytes})
    {
      warnings.clear();
      const auto previous = qInstallMessageHandler(collect);
      auto* loaded_doc = reload(ctx, *doc, QStringLiteral("switch-upgrade"));
      qInstallMessageHandler(previous);
      CHECK(warnings.filter("ports lost on load").empty());
      REQUIRE(loaded_doc);
      auto& loaded_itv = score::test::base_interval(*loaded_doc);
      auto& loaded
          = loaded_itv.processes.at(Id<Process::ProcessModel>{7777});
      auto& loaded_model
          = score::IDocument::get<Scenario::ScenarioDocumentModel>(*loaded_doc);
      const auto& lctx = loaded_doc->context();

      REQUIRE(loaded.inlets().size() == 4);
      auto* loaded_cases = qobject_cast<Process::ControlInlet*>(loaded.inlets()[1]);
      REQUIRE(loaded_cases);
      CHECK(loaded_cases->value() == saved_rows);
      auto* mode = qobject_cast<Process::ControlInlet*>(loaded.inlets()[2]);
      REQUIRE(mode);
      CHECK(mode->name() == "Select");
      CHECK(ossia::convert<int>(mode->value()) == ao::Switch::ByValue);
      auto* send = qobject_cast<Process::ControlInlet*>(loaded.inlets()[3]);
      REQUIRE(send);
      CHECK(send->name() == "Send");
      CHECK(ossia::convert<int>(send->value()) == ao::Switch::SendInput);

      REQUIRE(loaded.outlets().size() == 6);
      const QString names[]
          = {"Matched", "Unmatched", "Index", "a", "[0.0625, 1]", "Case 2"};
      for(std::size_t i = 0; i < std::size(names); i++)
        CHECK(loaded.outlets()[i]->name() == names[i]);
      CHECK(loaded.outlets()[3]->id().val() == 10000);
      CHECK(loaded.outlets()[4]->id().val() == 10001);
      CHECK(loaded.outlets()[5]->id().val() == 10002);

      REQUIRE(loaded_model.cables.size() == 4);
      for(const auto& [id, name] : expected)
      {
        INFO(name.toStdString());
        auto& c = loaded_model.cables.at(Id<Process::Cable>{id});
        auto* source = c.source().try_find(lctx);
        REQUIRE(source);
        CHECK(source == outlet_named(loaded, name));
        CHECK(ossia::contains(source->cables(), Path<Process::Cable>{c}));
      }
      for(auto* name : {"Matched", "Index"})
        CHECK(outlet_named(loaded, name)->cables().empty());
      auto& in = loaded_model.cables.at(Id<Process::Cable>{4});
      CHECK(in.sink().try_find(lctx) == loaded.inlets()[0]);
    }
  });
}

TEST_CASE(
    "A Switch saved before Send keeps its Mode as Select and its cables",
    "[avnd][switch][upgrade]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto& itv = score::test::base_interval(*doc);

    auto* other = score::test::add_process(*doc, switch_uuid, {});
    REQUIRE(other);

    auto* old = new oscr::ProcessModel<ModeSwitch>{
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{7778}, dctx, &itv};
    itv.processes.add(old);
    REQUIRE(old->inlets().size() == 3);
    auto* cases = qobject_cast<Process::ControlInlet*>(old->inlets()[1]);
    REQUIRE(cases);
    const auto saved_rows = rows({{10000, "Sin"}, {10001, "[0.5, 1.0]"}});
    cases->setValue(saved_rows);
    auto* mode = qobject_cast<Process::ControlInlet*>(old->inlets()[2]);
    REQUIRE(mode);
    REQUIRE(mode->name() == "Mode");
    mode->setValue(int(ao::Switch::ByIndex));
    REQUIRE(old->outlets().size() == 5);

    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto cable = [&](int id, Process::Outlet& from, Process::Inlet& to) {
      CommandDispatcher<>{dctx.commandStack}.submit<Dataflow::CreateCable>(
          model, Id<Process::Cable>{id}, Process::CableType::ImmediateGlutton, from, to);
    };
    cable(1, *old->outlets()[0], *other->inlets()[0]);
    cable(2, *old->outlets()[1], *other->inlets()[0]);
    cable(3, *old->outlets()[2], *other->inlets()[0]);
    cable(4, *old->outlets()[4], *other->inlets()[0]);
    cable(5, *other->outlets()[0], *old->inlets()[0]);
    REQUIRE(model.cables.size() == 5);

    const std::pair<int, QString> expected[]
        = {{1, "Matched"}, {2, "Unmatched"}, {3, "Index"}, {4, "[0.5, 1.0]"}};

    for(auto reload : {&score::test::reload_via_json, &score::test::reload_via_bytes})
    {
      warnings.clear();
      const auto previous = qInstallMessageHandler(collect);
      auto* loaded_doc = reload(ctx, *doc, QStringLiteral("switch-upgrade-send"));
      qInstallMessageHandler(previous);
      CHECK(warnings.filter("ports lost on load").empty());
      REQUIRE(loaded_doc);
      auto& loaded = score::test::base_interval(*loaded_doc)
                         .processes.at(Id<Process::ProcessModel>{7778});
      auto& loaded_model
          = score::IDocument::get<Scenario::ScenarioDocumentModel>(*loaded_doc);
      const auto& lctx = loaded_doc->context();

      REQUIRE(loaded.inlets().size() == 4);
      auto* loaded_cases = qobject_cast<Process::ControlInlet*>(loaded.inlets()[1]);
      REQUIRE(loaded_cases);
      CHECK(loaded_cases->value() == saved_rows);
      auto* select = qobject_cast<Process::ControlInlet*>(loaded.inlets()[2]);
      REQUIRE(select);
      CHECK(select->name() == "Select");
      CHECK(select->id() == mode->id());
      CHECK(ossia::convert<int>(select->value()) == ao::Switch::ByIndex);
      auto* send = qobject_cast<Process::ControlInlet*>(loaded.inlets()[3]);
      REQUIRE(send);
      CHECK(send->name() == "Send");
      CHECK(ossia::convert<int>(send->value()) == ao::Switch::SendInput);
      for(auto* port : {loaded.inlets()[0], loaded.inlets()[1], loaded.inlets()[2]})
        CHECK(port->id() != send->id());

      REQUIRE(loaded.outlets().size() == 5);
      const QString names[] = {"Matched", "Unmatched", "Index", "Sin", "[0.5, 1.0]"};
      for(std::size_t i = 0; i < std::size(names); i++)
        CHECK(loaded.outlets()[i]->name() == names[i]);

      REQUIRE(loaded_model.cables.size() == 5);
      for(const auto& [id, name] : expected)
      {
        INFO(name.toStdString());
        auto& c = loaded_model.cables.at(Id<Process::Cable>{id});
        auto* source = c.source().try_find(lctx);
        REQUIRE(source);
        CHECK(source == outlet_named(loaded, name));
        CHECK(ossia::contains(source->cables(), Path<Process::Cable>{c}));
      }
      CHECK(outlet_named(loaded, "Sin")->cables().empty());
      auto& in = loaded_model.cables.at(Id<Process::Cable>{5});
      CHECK(in.sink().try_find(lctx) == loaded.inlets()[0]);
    }
  });
}
