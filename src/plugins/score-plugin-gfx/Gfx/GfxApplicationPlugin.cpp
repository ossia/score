#include "GfxApplicationPlugin.hpp"

#include <Process/PreviewSettings.hpp>

#include <Execution/DocumentPlugin.hpp>

#include <score/actions/Menu.hpp>
#include <score/actions/MenuManager.hpp>
#include <score/actions/Toolbar.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QAction>
#include <QMenu>
#include <QToolBar>

namespace Gfx
{

DocumentPlugin::DocumentPlugin(const score::DocumentContext& ctx, QObject* parent)
    : score::DocumentPlugin{ctx, "Gfx::DocumentPlugin", parent}
    , context{ctx}
{
  auto& exec_plug = ctx.plugin<Execution::DocumentPlugin>();
  exec_plug.registerAction(exec);
}

DocumentPlugin::~DocumentPlugin() { }


ApplicationPlugin::ApplicationPlugin(const score::GUIApplicationContext& app)
    : GUIApplicationPlugin{app}
{
  // Early: the canvas watchers have to be in place before a context can be lost.
}

score::GUIElements ApplicationPlugin::makeGUIElements()
{
  GUIElements e;

  auto bar = new QToolBar{QObject::tr("Graphics")};

  auto preview_act = new QAction{QObject::tr("Show shader previews"), bar};
  preview_act->setCheckable(true);
  preview_act->setChecked(Process::PreviewSettings::instance().enabled());
  score::setHelp(
      preview_act,
      QObject::tr("Render the shader previews in the library and the inspector"));
  setIcons(
      preview_act, QStringLiteral(":/icons/shader_preview_on.png"),
      QStringLiteral(":/icons/shader_preview_hover.png"),
      QStringLiteral(":/icons/shader_preview_off.png"),
      QStringLiteral(":/icons/shader_preview_disabled.png"));

  QObject::connect(preview_act, &QAction::toggled, preview_act, [](bool checked) {
    Process::PreviewSettings::instance().setEnabled(checked);
  });

  auto probe_act = new QAction{QObject::tr("Show port previews on hover"), bar};
  probe_act->setCheckable(true);
  probe_act->setChecked(Process::PreviewSettings::instance().hoverProbes());
  score::setHelp(
      probe_act, QObject::tr(
                     "Preview what goes through a port or a cable on hover, "
                     "in every document"));
  setIcons(
      probe_act, QStringLiteral(":/icons/hover_probe_on.png"),
      QStringLiteral(":/icons/hover_probe_hover.png"),
      QStringLiteral(":/icons/hover_probe_off.png"),
      QStringLiteral(":/icons/hover_probe_disabled.png"));

  QObject::connect(probe_act, &QAction::toggled, probe_act, [](bool checked) {
    Process::PreviewSettings::instance().setHoverProbes(checked);
  });
  QObject::connect(
      &Process::PreviewSettings::instance(), &Process::PreviewSettings::hoverProbesChanged,
      probe_act, &QAction::setChecked);

  // The shader previews, of the library and the inspector, in the menu of
  // the port previews' button
  {
    auto menu = new QMenu;
    menu->setToolTipsVisible(true);
    menu->addAction(preview_act);
    QObject::connect(probe_act, &QObject::destroyed, menu, &QObject::deleteLater);
    probe_act->setMenu(menu);
  }
  bar->addAction(probe_act);
  score::setSkinIconSize(bar, 24);

  // Document toolbar: the ports hovered are in the timeline and the nodes
  score::setShownInViews(probe_act, (1u << 0) | (1u << 1));

  // And in the View menu
  context.menus.get().at(score::Menus::View()).menu()->addAction(preview_act);
  e.toolbars.emplace_back(
      bar, StringKey<score::Toolbar>("Graphics"), Qt::NoToolBarArea, 900);

  return e;
}

void ApplicationPlugin::on_createdDocument(score::Document& doc)
{
  doc.model().addPluginModel(new DocumentPlugin{doc.context(), &doc.model()});
}

}
