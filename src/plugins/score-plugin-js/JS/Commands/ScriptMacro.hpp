#pragma once
#include <JS/Commands/JSCommandFactory.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <QObject>

namespace JS
{
//! The edits of a script grouped in one undo step, named by the script.
class ScriptMacro final : public score::AggregateCommand
{
public:
  ScriptMacro() noexcept = default;
  explicit ScriptMacro(QString name) noexcept
      : m_name{std::move(name)}
  {
  }

  const CommandGroupKey& parentKey() const noexcept override
  {
    return JS::CommandFactoryName();
  }
  const CommandKey& key() const noexcept override { return static_key(); }
  QString description() const override
  {
    return m_name.isEmpty() ? QObject::tr("Script operation") : m_name;
  }
  static const CommandKey& static_key() noexcept
  {
    static const CommandKey var{"ScriptMacro"};
    return var;
  }

protected:
  void serializeImpl(DataStreamInput& s) const override
  {
    AggregateCommand::serializeImpl(s);
    s << m_name;
  }
  void deserializeImpl(DataStreamOutput& s) override
  {
    AggregateCommand::deserializeImpl(s);
    s >> m_name;
  }

private:
  QString m_name;
};
}

SCORE_COMMAND_DECL_T(JS::ScriptMacro)
