
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/UuidKeySerialization.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <JS/ApplicationPlugin.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <RemoteControl/ApplicationPlugin.hpp>
#include <RemoteControl/Controller/DocumentPlugin.hpp>
#include <RemoteControl/HttpServer/DocumentPlugin.hpp>
#include <RemoteControl/Settings/Model.hpp>
#include <RemoteControl/Websockets/DocumentPlugin.hpp>

#include <ossia/network/base/node.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>

namespace RemoteControl
{
ApplicationPlugin::ApplicationPlugin(const score::GUIApplicationContext& app)
    : GUIApplicationPlugin{app}
{
}

void ApplicationPlugin::initialize()
{
  auto& set = context.settings<Settings::Model>();
  QObject::connect(&set, &Settings::Model::ScriptNodeChanged, this, [this] {
    for(auto doc : context.documents.documents())
      updateScriptNode(*doc);
  });
}

void ApplicationPlugin::on_createdDocument(score::Document& doc)
{
  doc.model().addPluginModel(new WS::DocumentPlugin{doc.context(), &doc.model()});
  doc.model().addPluginModel(
      new Controller::DocumentPlugin{doc.context(), &doc.model()});
  doc.model().addPluginModel(
      new HttpServer::DocumentPlugin{doc.context(), &doc.model()});

  updateScriptNode(doc);
}

void ApplicationPlugin::updateScriptNode(score::Document& doc)
{
  auto lt = doc.context().findPlugin<LocalTree::DocumentPlugin>();
  if(!lt)
    return;

  auto& root = lt->device().get_root_node();
  const bool allowed = context.settings<Settings::Model>().scriptNodeAllowed();
  const bool present = root.find_child(std::string_view{"script"});
  if(allowed == present)
    return;

  if(!allowed)
  {
    root.remove_child(std::string{"script"});
    return;
  }

  auto js = context.findGuiApplicationPlugin<JS::ApplicationPlugin>();
  auto ws = doc.context().findPlugin<WS::DocumentPlugin>();
  if(!js || !ws)
    return;

  auto node = root.create_child("script");
  auto address = node->create_parameter(ossia::val_type::STRING);
  address->set_value(std::string{});
  address->set_access(ossia::access_mode::SET);
  address->add_callback([js, runs = ws->runsScripts()](const ossia::value& v) {
    if(!runs->load(std::memory_order_acquire))
      return;
    js->evaluateFromNetwork(QString::fromStdString(ossia::convert<std::string>(v)));
  });
}
}
