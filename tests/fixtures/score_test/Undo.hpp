#pragma once
// Commands undone and redone, against the file of the document.

#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/CommandData.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/Document.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace score::test
{
inline void submit(score::Document& doc, score::Command* cmd)
{
  CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
}

inline Scenario::ScenarioDocumentModel& scenario_document(score::Document& doc)
{
  return score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
}

inline Process::Cable&
connect(score::Document& doc, const Process::Port& from, const Process::Port& to)
{
  auto& model = scenario_document(doc);
  const auto id = getStrongId(model.cables);
  submit(
      doc, new Dataflow::CreateCable{
               model, id, Process::CableType::ImmediateGlutton, from, to});
  return model.cables.at(id);
}

inline void load_preset(
    score::Document& doc, const Process::ProcessModel& proc, Process::Preset preset)
{
  auto& ctx = doc.context();
  submit(
      doc, ctx.app.interfaces<Process::LoadPresetCommandFactoryList>().make(
               &Process::LoadPresetCommandFactory::make, proc, std::move(preset), ctx));
}

//! With the content of the scenarios sorted: it is kept in hash maps, whose
//! order means nothing.
inline QByteArray in_order(const QByteArray& saved)
{
  auto json = readJson(saved);
  const auto sort = [](auto& sort, rapidjson::Value& v) -> void {
    if(v.IsArray())
    {
      for(auto& e : v.GetArray())
        sort(sort, e);
    }
    else if(v.IsObject())
    {
      for(auto& m : v.GetObject())
      {
        sort(sort, m.value);
        const std::string_view key{m.name.GetString(), m.name.GetStringLength()};
        const bool elements = key == "Intervals" || key == "Events" || key == "States"
                              || key == "TimeNodes" || key == "Comments";
        if(!elements || !m.value.IsArray() || m.value.Empty() || !m.value[0].IsObject()
           || !m.value[0].HasMember("id"))
          continue;
        auto arr = m.value.GetArray();
        std::vector<rapidjson::Value> values;
        values.reserve(arr.Size());
        for(auto& e : arr)
          values.push_back(std::move(e));
        std::ranges::sort(
            values, {}, [](const rapidjson::Value& e) { return e["id"].GetInt(); });
        std::ranges::move(values, arr.begin());
      }
    }
  };
  sort(sort, json);
  JSONReader r;
  json.Accept(r.stream);
  return r.toByteArray();
}

inline QByteArray saved_in_order(score::Document& doc)
{
  return in_order(save_as_json(doc));
}

//! Where two files differ, for the message of a test.
inline std::string difference(const QByteArray& a, const QByteArray& b)
{
  if(a == b)
    return {};
  const auto [x, y] = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
  const auto at = std::max<qsizetype>(0, (x - a.begin()) - 150);
  return "\n--- " + a.mid(at, 400).toStdString() + "\n+++ "
         + b.mid(at, 400).toStdString();
}

//! Edits the document, and checks that undoing gives back the file it was,
//! that redoing gives the edited one, and that the commands read back from
//! bytes, as in a crash restore, do too. The edit stays.
template <typename F>
void check_undo(score::Document& doc, F&& edit)
{
  auto& stack = doc.commandStack();
  const auto before = saved_in_order(doc);
  const int from = stack.currentIndex();
  edit();
  const int steps = stack.currentIndex() - from;
  const auto after = saved_in_order(doc);

  const auto undo = [&] {
    for(int i = 0; i < steps; i++)
      stack.undoQuiet();
  };
  const auto redo = [&] {
    for(int i = 0; i < steps; i++)
      stack.redoQuiet();
  };
  undo();
  CHECK(difference(before, saved_in_order(doc)) == "");
  redo();
  CHECK(difference(after, saved_in_order(doc)) == "");
  undo();
  CHECK(difference(before, saved_in_order(doc)) == "");

  std::vector<std::unique_ptr<score::Command>> restored;
  for(int i = 0; i < steps; i++)
    restored.emplace_back(doc.context().app.instantiateUndoCommand(
        score::CommandData{*stack.command(from + i)}));
  for(auto& cmd : restored)
    cmd->redo(doc.context());
  CHECK(difference(after, saved_in_order(doc)) == "");
  for(auto it = restored.rbegin(); it != restored.rend(); ++it)
    (*it)->undo(doc.context());
  CHECK(difference(before, saved_in_order(doc)) == "");
  redo();
}
}
