#pragma once
// A box of the timeline with one process, and what a drag of that process
// carries.

#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QMimeData>

#include <catch2/catch_test_macros.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

#include <memory>

namespace score::test
{
//! As a drop on the timeline makes it
inline Scenario::IntervalModel& box_with_process(
    score::Document& doc, const UuidKey<Process::ProcessModel>& key, const QString& data,
    const QString& name = {})
{
  auto& scenario = base_scenario(doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto& box = m.createBox(
      scenario, TimeVal::fromMsecs(3000), TimeVal::fromMsecs(8000), 0.5);
  Scenario::addStartOnPlayTrigger(m, Scenario::startTimeSync(box, scenario));
  m.createProcess(box, key, data, QPointF{});
  if(!name.isEmpty())
    m.submit(new Scenario::Command::ChangeElementName{box, name});
  m.commit();
  return box;
}

//! From its node, or from the header of its slot
inline std::unique_ptr<QMimeData>
process_drag(const Process::ProcessModel& proc, bool slot = false)
{
  JSONReader r;
  r.stream.StartObject();
  Process::copyProcess(r, proc);
  r.obj["Path"] = score::IDocument::path(proc);
  r.obj["Duration"] = proc.duration().msec();
  r.obj["View"] = slot ? QStringLiteral("Small") : QStringLiteral("Nodal");
  if(slot)
    r.obj["SlotIndex"] = 0;
  r.stream.EndObject();
  auto mime = std::make_unique<QMimeData>();
  mime->setData(score::mime::layerdata(), r.toByteArray());
  return mime;
}

//! Whether the box is still there once its only process, dragged by its slot or
//! by its node, is taken elsewhere by `drop`, which gives false if it did not happen. Undone after.
template <typename F>
bool box_stays(
    score::Document& doc, Scenario::IntervalModel& box, bool slot, F&& drop)
{
  auto& scenario = base_scenario(doc);
  const auto id = box.id();
  const auto index = doc.commandStack().currentIndex();
  const auto mime = process_drag(*box.processes.begin(), slot);
  const bool dropped = drop(*mime);
  CHECK(dropped);
  const auto it = scenario.intervals.find(id);
  const bool stays = it != scenario.intervals.end();
  if(stays)
    CHECK(it->processes.empty());
  CHECK(doc.commandStack().currentIndex() == index + 1);
  doc.commandStack().undo();
  const auto back = scenario.intervals.find(id);
  CHECK(back != scenario.intervals.end());
  if(back != scenario.intervals.end())
    CHECK(back->processes.size() == 1);
  return stays;
}
}
