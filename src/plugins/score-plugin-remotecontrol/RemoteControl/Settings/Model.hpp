#pragma once
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>

#include <score_plugin_remotecontrol_export.h>

namespace RemoteControl
{
namespace Settings
{
class SCORE_PLUGIN_REMOTECONTROL_EXPORT Model : public score::SettingsDelegateModel
{
  W_OBJECT(Model)
  bool m_Enabled{false};
  bool m_ServerEnabled{false};
  QString m_WebUiPath{};
  QString m_ServerAddress{"0.0.0.0"};
  unsigned short m_ServerPort{8080};
  bool m_ScriptNode{false};

public:
  Model(
      const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
      const score::ApplicationContext& ctx);

  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_REMOTECONTROL_EXPORT, bool, Enabled)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_REMOTECONTROL_EXPORT, QString, WebUiPath)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_REMOTECONTROL_EXPORT, QString, ServerAddress)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_REMOTECONTROL_EXPORT, unsigned short, ServerPort)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_REMOTECONTROL_EXPORT, bool, ServerEnabled)

  /** Whether the local device has a "/script" node evaluating any JavaScript
   * sent to it. The local device listens on every interface, so this lets
   * anyone on the network run code in score; it is off unless the user turns
   * it on, or SCORE_ALLOW_REMOTE_SCRIPTS=1 is set for this process.
   */
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_REMOTECONTROL_EXPORT, bool, ScriptNode)

public:
  bool scriptNodeAllowed() const noexcept;
};

SCORE_SETTINGS_PARAMETER(Model, Enabled)
SCORE_SETTINGS_PARAMETER(Model, WebUiPath)
SCORE_SETTINGS_PARAMETER(Model, ServerAddress)
SCORE_SETTINGS_PARAMETER(Model, ServerPort)
SCORE_SETTINGS_PARAMETER(Model, ServerEnabled)
SCORE_SETTINGS_PARAMETER(Model, ScriptNode)
}
}
