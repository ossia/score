#pragma once
#include <score/plugins/application/GUIApplicationPlugin.hpp>

#include <QObject>

namespace RemoteControl
{
class ApplicationPlugin final
    : public QObject
    , public score::GUIApplicationPlugin
{
public:
  ApplicationPlugin(const score::GUIApplicationContext& app);

protected:
  void initialize() override;
  void on_createdDocument(score::Document& doc) override;

private:
  //! Adds or removes the local device's "/script" node to match the settings.
  void updateScriptNode(score::Document& doc);
};
}
