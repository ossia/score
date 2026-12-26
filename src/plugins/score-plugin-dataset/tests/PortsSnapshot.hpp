#pragma once
// The ports of processes and the cables of a document as text, to compare a
// state before and after an undo or a redo: each port's id, name, type,
// address and the cables it lists, and each cable's two ends.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <initializer_list>
#include <string>
#include <vector>

namespace score::test
{
inline std::string portsAndCables(
    const Scenario::ScenarioDocumentModel& sm,
    std::initializer_list<const Process::ProcessModel*> procs,
    const score::DocumentContext& ctx)
{
  std::string out;
  const auto port = [&](const char* kind, const Process::Port& p) {
    std::vector<int32_t> ids;
    for(const auto& c : p.cables())
      ids.push_back(c.unsafePath().vec().back().id());
    std::ranges::sort(ids);
    out += std::string{"  "} + kind + " " + std::to_string(p.id().val()) + " \""
           + p.name().toStdString() + "\" type " + std::to_string(int(p.type()))
           + " address \"" + p.address().toString().toStdString() + "\" unit \""
           + std::string{ossia::get_pretty_unit_text(p.unit().get())} + "\" cables";
    for(int32_t id : ids)
      out += " " + std::to_string(id);
    out += "\n";
  };
  for(auto* proc : procs)
  {
    out += "process " + std::to_string(proc->id().val()) + "\n";
    for(auto* p : proc->inlets())
      port("in", *p);
    for(auto* p : proc->outlets())
      port("out", *p);
  }
  std::vector<std::string> cables;
  for(const auto& c : sm.cables)
  {
    const auto end = [&](const auto& path) {
      auto* p = path.try_find(ctx);
      if(!p)
        return std::string{"(none)"};
      return std::to_string(qobject_cast<Process::ProcessModel*>(p->parent())->id().val())
             + "/" + std::to_string(p->id().val()) + " \"" + p->name().toStdString()
             + "\"";
    };
    cables.push_back(
        "cable " + std::to_string(c.id().val()) + " " + end(c.source()) + " -> "
        + end(c.sink()) + "\n");
  }
  std::ranges::sort(cables);
  for(auto& c : cables)
    out += c;
  return out;
}

//! Every cable's ends list it, every port's cables exist and have it as an end.
inline void requireCablesListedAtBothEnds(
    const Scenario::ScenarioDocumentModel& sm,
    std::initializer_list<const Process::ProcessModel*> procs,
    const score::DocumentContext& ctx)
{
  for(auto* proc : procs)
  {
    const auto check = [&](const Process::Port& port) {
      for(auto& path : port.cables())
      {
        INFO("port " << port.name().toStdString());
        auto* c = path.try_find(ctx);
        REQUIRE(c != nullptr);
        CHECK((c->source().try_find(ctx) == &port || c->sink().try_find(ctx) == &port));
      }
    };
    for(auto* p : proc->inlets())
      check(*p);
    for(auto* p : proc->outlets())
      check(*p);
  }
  for(auto& c : sm.cables)
  {
    auto* src = c.source().try_find(ctx);
    auto* snk = c.sink().try_find(ctx);
    REQUIRE(src);
    REQUIRE(snk);
    const auto lists = [&](const Process::Port& p) {
      return std::ranges::any_of(p.cables(), [&](auto& path) {
        return path.unsafePath().vec().back().id() == c.id().val();
      });
    };
    CHECK(lists(*src));
    CHECK(lists(*snk));
  }
}
}
