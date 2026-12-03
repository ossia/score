#include "GfxApplicationPlugin.hpp"

#include <Process/PreviewSettings.hpp>

#include <Gfx/Graph/ScreenPlacement.hpp>

#include <score/gfx/DisplayConfig.hpp>

#include <QApplication>
#include <QShortcut>

#include <Execution/DocumentPlugin.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QAction>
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
  installEditorEscapeHatch();
}

void ApplicationPlugin::installEditorEscapeHatch()
{
  // A machine with no window manager can end up showing a render output and
  // nothing else -- by configuration, or because a display setting was wrong
  // and there is no desktop to fix it from. Without a way back the only remedy
  // is a keyboard on another machine, and on an appliance there may not be one.
  if(!score::gfx::oneWindowPerScreen())
    return;

  auto* shortcut = new QShortcut{
      QKeySequence{Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_E}, qApp};
  shortcut->setContext(Qt::ApplicationShortcut);
  QObject::connect(
      shortcut, &QShortcut::activated, qApp, [] { score::gfx::restartIntoEditor(); });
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
      probe_act, QObject::tr("Preview what goes through a port or a cable on hover"));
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

  // The toggles are view switches, not edition tools: they take the far end
  // of the row instead of sitting in the tools' run.
  auto spacer = new QWidget{bar};
  spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  bar->addWidget(spacer);
  bar->addAction(probe_act);
  bar->addAction(preview_act);
  bar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  score::setSkinIconSize(bar, 24);

  e.toolbars.emplace_back(
      bar, StringKey<score::Toolbar>("Graphics"), Qt::TopToolBarArea, 900);

  return e;
}

void ApplicationPlugin::on_createdDocument(score::Document& doc)
{
  doc.model().addPluginModel(new DocumentPlugin{doc.context(), &doc.model()});
}

}
