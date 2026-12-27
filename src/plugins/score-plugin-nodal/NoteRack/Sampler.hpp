#pragma once
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <QPointF>

#include <score_plugin_nodal_export.h>

class QString;
namespace score
{
struct ApplicationContext;
struct DocumentContext;
}
namespace Process
{
class ControlInlet;
class ProcessModel;
}
namespace Scenario::Command
{
class Macro;
}
namespace NoteRack
{
/**
 * @brief What plays the sounds that are dropped on the pads.
 *
 * score has no sampler: whoever has one registers one of these.
 */
class SCORE_PLUGIN_NODAL_EXPORT PadSampler : public score::InterfaceBase
{
  SCORE_INTERFACE(PadSampler, "c0b8f7a4-6d1e-4f5b-9a52-8f0f3f8d2e17")
public:
  ~PadSampler() override;

  virtual bool isThere(const score::ApplicationContext& ctx) const = 0;
  virtual bool takes(const QString& file) const = 0;
  //! In the graph of a pad, with the file loaded. It takes notes.
  virtual Process::ProcessModel* make(
      Scenario::Command::Macro& m, const Process::ProcessModel& graph,
      const QString& file, QPointF pos, const score::DocumentContext& ctx) const = 0;
  //! Whether this process is one that it makes.
  virtual bool made(const Process::ProcessModel& process) const = 0;
  //! Another file in one that it made: the rest stays as it is.
  virtual void load(
      Scenario::Command::Macro& m, const Process::ProcessModel& sampler,
      const QString& file, const score::DocumentContext& ctx) const = 0;
  //! What it plays, as it is saved; empty when that is not known.
  virtual QString file(const Process::ProcessModel& sampler) const;
  //! The control which says what note plays the file at its own pitch. That of the
  //! pad goes there, for as long as the pad sends its own. Null without one: the
  //! file then plays as it does for the note of the pad.
  virtual Process::ControlInlet*
  rootNote(const Process::ProcessModel& sampler) const = 0;
};

class SCORE_PLUGIN_NODAL_EXPORT PadSamplerList final
    : public score::InterfaceList<PadSampler>
{
public:
  ~PadSamplerList();

  //! Null without any.
  const PadSampler*
  find(const QString& file, const score::ApplicationContext& ctx) const;

  //! PadSampler::rootNote of the one that made this process
  Process::ControlInlet* rootNote(const Process::ProcessModel& process) const;
};

//! Minibang, of the Synthimi add-on.
class MinibangSampler final : public PadSampler
{
  SCORE_CONCRETE("3e6f5f0a-7c0b-4c39-8f63-52a3b1d6e0c9")
public:
  bool isThere(const score::ApplicationContext& ctx) const override;
  bool takes(const QString& file) const override;
  Process::ProcessModel* make(
      Scenario::Command::Macro& m, const Process::ProcessModel& graph,
      const QString& file, QPointF pos,
      const score::DocumentContext& ctx) const override;
  bool made(const Process::ProcessModel& process) const override;
  void load(
      Scenario::Command::Macro& m, const Process::ProcessModel& sampler,
      const QString& file, const score::DocumentContext& ctx) const override;
  QString file(const Process::ProcessModel& sampler) const override;
  Process::ControlInlet* rootNote(const Process::ProcessModel& sampler) const override;
};
}
