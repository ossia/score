// Default values of controls as a new process shows them.
#include <Process/Dataflow/Port.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_all.hpp>

#include <functional>

namespace
{
Process::ControlInlet* control(Process::ProcessModel& p, const QString& name)
{
  for(auto in : p.inlets())
    if(in->name() == name)
      return qobject_cast<Process::ControlInlet*>(in);
  return nullptr;
}

//! Rewrites, in a saved document, the inlets of every process with this uuid:
//! a document saved when the process had other ports.
QByteArray editInlets(
    const QByteArray& json, const QString& uuid,
    const std::function<void(QJsonArray&)>& edit)
{
  std::function<void(QJsonValueRef)> walk;
  walk = [&](QJsonValueRef v) {
    if(v.isObject())
    {
      auto o = v.toObject();
      if(o.value("uuid").toString() == uuid && o.contains("Inlets"))
      {
        auto inlets = o.value("Inlets").toArray();
        edit(inlets);
        o["Inlets"] = inlets;
      }
      for(auto it = o.begin(); it != o.end(); ++it)
        walk(it.value());
      v = o;
    }
    else if(v.isArray())
    {
      auto a = v.toArray();
      for(auto it = a.begin(); it != a.end(); ++it)
        walk(*it);
      v = a;
    }
  };
  QJsonObject root = QJsonDocument::fromJson(json).object();
  for(auto it = root.begin(); it != root.end(); ++it)
    walk(it.value());
  return QJsonDocument{root}.toJson(QJsonDocument::Compact);
}

//! Loads \p json as a document and returns its process with the id of \p like.
Process::ProcessModel* reloadedAs(
    const score::GUIApplicationContext& app, const QByteArray& json,
    const Process::ProcessModel& like)
{
  auto& delegates = app.interfaces<score::DocumentDelegateList>();
  auto loaded = app.docManager.loadDocument(
      app, QStringLiteral("old"), json, JSONObject::type(), *delegates.begin());
  REQUIRE(loaded);
  for(auto& p : score::test::base_interval(*loaded).processes)
    if(p.id() == like.id())
      return &p;
  return nullptr;
}
}

// halp::range only has a scalar init; an xyz control with a different default
// per axis sets it in its constructor, and the control must show that.
TEST_CASE("a new camera looks from 1 1 1 at the origin", "[integration][threedim]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto cam = score::test::add_process(
        *doc, QStringLiteral("4c91b5e2-8d76-4ab3-9f14-6e0d8b3a2c57"), {});
    if(!cam)
      SKIP("score-plugin-threedim is not built");
    auto eye = control(*cam, QStringLiteral("Eye"));
    auto target = control(*cam, QStringLiteral("Target"));
    REQUIRE(eye);
    REQUIRE(target);
    CHECK(eye->value() == ossia::value{ossia::vec3f{1.f, 1.f, 1.f}});
    CHECK(eye->init() == ossia::value{ossia::vec3f{1.f, 1.f, 1.f}});
    CHECK(target->value() == ossia::value{ossia::vec3f{0.f, 0.f, 0.f}});
  });
}

TEST_CASE("a new camera has the intrinsics of a 1080p image", "[integration][threedim]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto cam = score::test::add_process(
        *doc, QStringLiteral("4c91b5e2-8d76-4ab3-9f14-6e0d8b3a2c57"), {});
    if(!cam)
      SKIP("score-plugin-threedim is not built");
    const std::pair<QString, ossia::vec2f> expected[]{
        {QStringLiteral("Lens shift"), {0.f, 0.f}},
        {QStringLiteral("Focal length"), {1000.f, 1000.f}},
        {QStringLiteral("Principal point"), {959.5f, 539.5f}},
        {QStringLiteral("Image size"), {1920.f, 1080.f}}};
    for(const auto& [name, value] : expected)
    {
      CAPTURE(name.toStdString());
      auto port = control(*cam, name);
      REQUIRE(port);
      CHECK(port->value() == ossia::value{value});
      CHECK(port->init() == ossia::value{value});
    }
  });
}

namespace
{
const QString shell_uuid = QStringLiteral("7e4ae744-1825-4f1c-9fc9-675e41f316bc");

// Only the first n inlets of every process with this uuid, as a document
// saved when the process only had those.
QByteArray keepFirstInlets(const QByteArray& json, const QString& uuid, int n)
{
  return editInlets(json, uuid, [n](QJsonArray& inlets) {
    while(inlets.size() > n)
      inlets.removeLast();
  });
}
}

TEST_CASE(
    "the shell command has an interpreter, and older documents get it",
    "[integration][shell]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto sh = score::test::add_process(*doc, shell_uuid, {});
    if(!sh)
      SKIP("the shell command is not built");
    REQUIRE(sh->inlets().size() == 3);
    CHECK(sh->inlets()[0]->name() == QStringLiteral("Script"));
    auto interp = control(*sh, QStringLiteral("Interpreter"));
    auto custom = control(*sh, QStringLiteral("Custom command"));
    REQUIRE(interp);
    REQUIRE(custom);
    // A combobox, not a row of buttons.
    CHECK(qobject_cast<Process::ComboBox*>(interp));
    CHECK(custom->value() == ossia::value{std::string{"/bin/bash -c %s"}});

    control(*sh, QStringLiteral("Script"))->setValue(std::string{"echo old"});
    const auto old = keepFirstInlets(score::test::save_as_json(*doc), shell_uuid, 1);
    REQUIRE(old != score::test::save_as_json(*doc));

    auto reloaded = reloadedAs(app, old, *sh);
    REQUIRE(reloaded);
    REQUIRE(reloaded->inlets().size() == 3);
    CHECK(control(*reloaded, QStringLiteral("Script"))->value()
          == ossia::value{std::string{"echo old"}});
    CHECK(control(*reloaded, QStringLiteral("Interpreter")));
  });
}

TEST_CASE("Spigot is available as a process", "[integration][utilities]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto sp = score::test::add_process(
        *doc, QStringLiteral("8b75d69b-5ce4-4360-a066-c4a7f37f3353"), {});
    REQUIRE(sp);
    CHECK(control(*sp, QStringLiteral("Enabled")));
  });
}

namespace
{
// The type of a named inlet of every process with this uuid rewritten: a
// document saved when that port was of another kind.
QByteArray retypeInlet(
    const QByteArray& json, const QString& proc, const QString& port, const QString& type)
{
  return editInlets(json, proc, [&](QJsonArray& inlets) {
    for(auto i = 0; i < inlets.size(); i++)
    {
      auto in = inlets[i].toObject();
      if(in.value("Custom").toString() != port)
        continue;
      in["uuid"] = type;
      if(type == QStringLiteral("feb87e84-e0d2-428f-96ff-a123ac964f59"))
      {
        // A maintained button's value
        in["Value"] = QJsonObject{{"Bool", false}};
        in["Init"] = QJsonObject{{"Bool", false}};
        in["Domain"] = QJsonObject{{"Bool", QJsonValue{}}};
      }
      else if(type == QStringLiteral("769dd38a-bfb3-4dc6-b52a-b6abb7afe2a3"))
      {
        // A value inlet has no value of its own
        in.remove("Value");
        in.remove("Init");
        in.remove("Domain");
      }
      inlets[i] = in;
    }
  });
}
}

TEST_CASE(
    "a buffer queue saved with an impulse Clear and a Bang value inlet gets the declared kinds",
    "[integration][utilities][queue]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const QString queue = QStringLiteral("8f68b81e-e5ba-4a10-a888-6581a5d770fe");
    auto doc = score::test::new_document(app);
    auto q = score::test::add_process(*doc, queue, {});
    REQUIRE(q);
    CHECK(qobject_cast<Process::Button*>(control(*q, QStringLiteral("Clear"))));
    CHECK(qobject_cast<Process::ImpulseButton*>(control(*q, QStringLiteral("Bang"))));

    // A cable into Clear, which the upgrade must keep
    auto spigot = score::test::add_process(
        *doc, QStringLiteral("8b75d69b-5ce4-4360-a066-c4a7f37f3353"), {});
    REQUIRE(spigot);
    auto& dp
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate());
    CommandDispatcher<>{doc->context().commandStack}.submit(new Dataflow::CreateCable{
        dp, Id<Process::Cable>{4242}, Process::CableType::ImmediateGlutton,
        *spigot->outlets()[0], *control(*q, QStringLiteral("Clear"))});
    REQUIRE(control(*q, QStringLiteral("Clear"))->cables().size() == 1);

    auto old = score::test::save_as_json(*doc);
    // Clear as an impulse button, as some documents saved it
    old = retypeInlet(old, queue, QStringLiteral("Clear"),
                      QStringLiteral("7cd210d3-ebd1-4f71-9de6-cccfb639cbc3")); // ImpulseButton
    old = retypeInlet(old, queue, QStringLiteral("Bang"),
                      QStringLiteral("769dd38a-bfb3-4dc6-b52a-b6abb7afe2a3")); // ValueInlet
    auto reloaded = reloadedAs(app, old, *q);
    REQUIRE(reloaded);
    CHECK(reloaded->inlets().size() == q->inlets().size());
    CHECK(qobject_cast<Process::Button*>(control(*reloaded, QStringLiteral("Clear"))));
    CHECK(qobject_cast<Process::ImpulseButton*>(control(*reloaded, QStringLiteral("Bang"))));

    // The cable came through, on both ends
    auto clear = control(*reloaded, QStringLiteral("Clear"));
    REQUIRE(clear->cables().size() == 1);
    auto& loaded = score::IDocument::documentContext(*reloaded);
    auto& rdp = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        loaded.document);
    REQUIRE(rdp.cables.size() == 1);
    CHECK(&rdp.cables.begin()->sink().find(loaded) == clear);
  });
}

TEST_CASE(
    "a buffer queue shows its modes and data by label, and reloads what was chosen",
    "[integration][utilities][queue]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const QString queue = QStringLiteral("8f68b81e-e5ba-4a10-a888-6581a5d770fe");
    auto doc = score::test::new_document(app);
    auto q = score::test::add_process(*doc, queue, {});
    REQUIRE(q);
    auto mode = qobject_cast<Process::ComboBox*>(control(*q, QStringLiteral("Mode")));
    auto data = qobject_cast<Process::ComboBox*>(control(*q, QStringLiteral("Data")));
    auto pop = control(*q, QStringLiteral("Pop"));
    REQUIRE(mode);
    REQUIRE(data);
    REQUIRE(pop);
    const auto labels = [](const Process::ComboBox& c) {
      std::vector<QString> res;
      for(int i = 0; i < int(c.getValues().size()); i++)
      {
        CHECK(c.getValues()[i].second == ossia::value{i});
        res.push_back(c.getValues()[i].first);
      }
      return res;
    };
    CHECK(
        labels(*mode)
        == std::vector<QString>{
            "Every tick", "On input", "On change", "When full", "On input, when full",
            "On change, when full", "On bang", "On bang, pop oldest"});
    CHECK(labels(*data) == std::vector<QString>{"Oldest", "Newest", "Whole buffer"});
    CHECK(mode->value() == ossia::value{0});
    CHECK(data->value() == ossia::value{0});

    mode->setValue(7);
    data->setValue(2);
    pop->setValue(true);
    auto reloaded = reloadedAs(app, score::test::save_as_json(*doc), *q);
    REQUIRE(reloaded);
    CHECK(control(*reloaded, QStringLiteral("Mode"))->value() == ossia::value{7});
    CHECK(control(*reloaded, QStringLiteral("Data"))->value() == ossia::value{2});
    CHECK(control(*reloaded, QStringLiteral("Pop"))->value() == ossia::value{true});
  });
}

#include <Crousti/Executor.hpp>
#include <Crousti/ProcessModel.hpp>
#include <halp/file_port.hpp>

TEST_CASE("the file objects pick their path with a file dialog", "[integration][files]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto read = score::test::add_process(
        *doc, QStringLiteral("f82d1b69-c381-4eef-86c3-506d42b3d8e1"), {});
    auto line = score::test::add_process(
        *doc, QStringLiteral("0d2bd0c7-392c-45ec-bd70-6be4937f0348"), {});
    auto write = score::test::add_process(
        *doc, QStringLiteral("810761ce-52ea-4105-8bb3-598d5692c20f"), {});
    REQUIRE(read);
    REQUIRE(line);
    REQUIRE(write);
    CHECK(qobject_cast<Process::FileChooser*>(control(*read, QStringLiteral("Path"))));
    CHECK(qobject_cast<Process::FileChooser*>(control(*line, QStringLiteral("Path"))));
    // A new file cannot be picked from an open-file dialog: typed.
    CHECK(qobject_cast<Process::LineEdit*>(control(*write, QStringLiteral("Path"))));

    // A document from when the read path was a line edit keeps its path.
    control(*read, QStringLiteral("Path"))->setValue(std::string{"/data/in.txt"});
    const QString readUuid = QStringLiteral("f82d1b69-c381-4eef-86c3-506d42b3d8e1");
    auto old = retypeInlet(
        score::test::save_as_json(*doc), readUuid, QStringLiteral("Path"),
        QStringLiteral("9ae797ea-d94c-4792-acec-9ec1932bae5d")); // LineEdit
    auto reloaded = reloadedAs(app, old, *read);
    REQUIRE(reloaded);
    auto path = control(*reloaded, QStringLiteral("Path"));
    CHECK(qobject_cast<Process::FileChooser*>(path));
    CHECK(path->value() == ossia::value{std::string{"/data/in.txt"}});
  });
}

TEST_CASE("a write path expands %t and %n, a read path does not", "[integration][files]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& ctx = doc->context();
    const ossia::value in{std::string{"/tmp/score-test-%t-%n.txt"}};
    auto w = oscr::resolveControlPath<halp::save_file_path<"Path">>(in, ctx);
    auto r = oscr::resolveControlPath<halp::file_path<"Path">>(in, ctx);
    const auto ws = w.get<std::string>();
    CHECK(ws.find("%t") == std::string::npos);
    CHECK(ws.find("%n") == std::string::npos);
    CHECK(ws.rfind("/tmp/score-test-", 0) == 0);
    CHECK(r.get<std::string>() == "/tmp/score-test-%t-%n.txt");
  });
}

TEST_CASE("Enumerator is available as a process", "[integration][utilities]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto e = score::test::add_process(
        *doc, QStringLiteral("7e998d33-864d-4483-83f4-a9db48e5703f"), {});
    REQUIRE(e);
    CHECK(control(*e, QStringLiteral("Mode")));
    CHECK(control(*e, QStringLiteral("Interval")));
  });
}

namespace
{
// A saved document where Value delay's In is a float slider: its inlet takes
// the kind, range and value of the Feedback slider.
QByteArray valueDelayInAsSlider(const QByteArray& json, const QString& proc)
{
  return editInlets(json, proc, [](QJsonArray& inlets) {
    QJsonObject slider;
    for(auto i : inlets)
      if(i.toObject().value("Custom").toString() == "Feedback")
        slider = i.toObject();
    REQUIRE(!slider.isEmpty());
    for(auto i = 0; i < inlets.size(); i++)
    {
      auto in = inlets[i].toObject();
      if(in.value("Custom").toString() != "In")
        continue;
      for(auto key : {"uuid", "Domain", "Init"})
        in[key] = slider[key];
      in["Value"] = QJsonObject{{"Float", 0.5}};
      inlets[i] = in;
    }
  });
}
}

TEST_CASE(
    "a value delay saved with a float slider In loads it as a value inlet",
    "[integration][utilities][delay]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const QString delay = QStringLiteral("39a7a489-a86b-4eaa-a617-ec2c9d559744");
    auto doc = score::test::new_document(app);
    auto d = score::test::add_process(*doc, delay, {});
    REQUIRE(d);
    REQUIRE(d->inlets()[0]->name() == "In");
    CHECK(!qobject_cast<Process::ControlInlet*>(d->inlets()[0]));
    CHECK(qobject_cast<Process::ValueInlet*>(d->inlets()[0]));

    // A cable into In, which the upgrade must keep
    auto spigot = score::test::add_process(
        *doc, QStringLiteral("8b75d69b-5ce4-4360-a066-c4a7f37f3353"), {});
    REQUIRE(spigot);
    auto& dp
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate());
    CommandDispatcher<>{doc->context().commandStack}.submit(new Dataflow::CreateCable{
        dp, Id<Process::Cable>{4243}, Process::CableType::ImmediateGlutton,
        *spigot->outlets()[0], *d->inlets()[0]});

    auto old = valueDelayInAsSlider(score::test::save_as_json(*doc), delay);
    auto reloaded = reloadedAs(app, old, *d);
    REQUIRE(reloaded);
    CHECK(reloaded->inlets().size() == d->inlets().size());
    auto* in = reloaded->inlets()[0];
    CHECK(in->name() == "In");
    CHECK(!qobject_cast<Process::ControlInlet*>(in));
    CHECK(qobject_cast<Process::ValueInlet*>(in));
    CHECK(in->id() == d->inlets()[0]->id());

    // The cable came through, on both ends
    REQUIRE(in->cables().size() == 1);
    auto& loaded = score::IDocument::documentContext(*reloaded);
    auto& rdp = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(
        loaded.document);
    REQUIRE(rdp.cables.size() == 1);
    CHECK(&rdp.cables.begin()->sink().find(loaded) == in);
  });
}
