#pragma once
#include <Dataflow/Commands/CableHelpers.hpp>
#include <Media/Commands/MediaCommandFactory.hpp>

#include <score/command/Command.hpp>

#include <score_plugin_vst_export.h>

namespace Process
{
class Port;
class Cable;
class Inlet;
}
namespace vst
{
class Model;
class ControlInlet;
const CommandGroupKey& CommandFactoryName();

class SetControl final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetControl, "Set a control")

public:
  SetControl(const ControlInlet& obj, float newval);
  virtual ~SetControl();

  void undo(const score::DocumentContext& ctx) const final override;
  void redo(const score::DocumentContext& ctx) const final override;
  void update(const ControlInlet& obj, float newval);

protected:
  void serializeImpl(DataStreamInput& stream) const final override;
  void deserializeImpl(DataStreamOutput& stream) final override;

private:
  Path<ControlInlet> m_path;
  float m_old, m_new;
};

class SCORE_PLUGIN_VST_TEST_EXPORT CreateControl final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), CreateControl, "Create a control")

public:
  CreateControl(const Model& obj, int fxNum, float value);
  virtual ~CreateControl();
  void undo(const score::DocumentContext& ctx) const final override;
  void redo(const score::DocumentContext& ctx) const final override;

protected:
  void serializeImpl(DataStreamInput& stream) const final override;
  void deserializeImpl(DataStreamOutput& stream) final override;

private:
  Path<Model> m_path;
  int m_fxNum{};
  float m_val{};
};

class SCORE_PLUGIN_VST_TEST_EXPORT RemoveControl final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveControl, "Remove a control")

public:
  RemoveControl(const Model& obj, Id<Process::Port> id);
  virtual ~RemoveControl();
  void undo(const score::DocumentContext& ctx) const final override;
  void redo(const score::DocumentContext& ctx) const final override;

protected:
  void serializeImpl(DataStreamInput& stream) const final override;
  void deserializeImpl(DataStreamOutput& stream) final override;

private:
  Path<Model> m_path;
  Id<Process::Port> m_id;
  uint32_t m_index{};
  QByteArray m_control;
  Dataflow::SerializedCables m_cables;
};
}
