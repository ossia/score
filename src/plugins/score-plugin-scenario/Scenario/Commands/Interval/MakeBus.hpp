#pragma once
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/command/Command.hpp>

#include <ossia/detail/algorithms.hpp>

namespace Scenario
{
class IntervalModel;
class ScenarioDocumentModel;
}
namespace Scenario::Command
{
class SetBus final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetBus, "Make an interval a group")
public:
  SetBus(const ScenarioDocumentModel& src, const IntervalModel& tgt, bool bus)
      : m_doc{src}
      , m_itv{tgt}
      , m_old{ossia::contains(src.busIntervals, &tgt)}
      , m_new{bus}
      , m_soloed{tgt.soloed()}
      , m_index{int32_t(ossia::index_in_container(src.busIntervals, &tgt))}
  {
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    auto& doc = m_doc.find(ctx);
    auto& itv = m_itv.find(ctx);
    if(m_old)
    {
      itv.setSoloed(m_soloed);
      doc.addBus(&itv, m_index);
    }
    else
    {
      doc.removeBus(&itv);
      itv.setSoloed(m_soloed);
    }
  }
  void redo(const score::DocumentContext& ctx) const override
  {
    auto& doc = m_doc.find(ctx);
    auto& itv = m_itv.find(ctx);
    // Only groups can be soloed: one that stops being one is no longer, and a
    // copy of one that was does not start soloed.
    if(m_new)
    {
      if(!m_old)
        itv.setSoloed(false);
      doc.addBus(&itv);
    }
    else
    {
      doc.removeBus(&itv);
      itv.setSoloed(false);
    }
  }

protected:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_doc << m_itv << m_old << m_new << m_soloed << m_index;
  }
  void deserializeImpl(DataStreamOutput& s) override
  {
    s >> m_doc >> m_itv >> m_old >> m_new >> m_soloed >> m_index;
  }

private:
  Path<ScenarioDocumentModel> m_doc;
  Path<IntervalModel> m_itv;

  int32_t m_index{-1};
  bool m_old{}, m_new{}, m_soloed{};
};
}
