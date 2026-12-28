// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ApplicationInterface.hpp"
#include "ApplicationLocale.hpp"

#include <score/command/Validity/ValidityCheckerList.hpp>
#include <score/graphics/BackgroundRenderer.hpp>
#include <score/model/ComponentSerialization.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/model/Skin.hpp>
#include <score/plugins/ProjectSettings/ProjectSettingsFactory.hpp>
#include <core/document/ProjectInfo.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/plugins/panel/PanelDelegateFactory.hpp>
#include <score/plugins/qt_interfaces/CommandFactory_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryFamily_QtInterface.hpp>
#include <score/plugins/qt_interfaces/FactoryInterface_QtInterface.hpp>
#include <score/plugins/qt_interfaces/GUIApplicationPlugin_QtInterface.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>

#include <core/application/ApplicationRegistrar.hpp>
#include <core/messages/MessagesPanel.hpp>
#include <core/plugin/PluginManager.hpp>
#include <core/presenter/CoreApplicationPlugin.hpp>
#include <core/undo/Panel/UndoPanelFactory.hpp>
#include <core/undo/UndoApplicationPlugin.hpp>
#include <core/view/Window.hpp>

#include <QFile>
#include <QGuiApplication>
#include <QModelIndex>
#include <QResource>

#include <algorithm>

#if defined(__EMSCRIPTEN__)
#include <QMainWindow>

#include <qpa/qwindowsysteminterface.h>
#endif

static void loadResources()
{
// Note: Q_INIT_RESOURCE must be invoked outside of any namespace
#if defined(SCORE_STATIC_PLUGINS)
  Q_INIT_RESOURCE(score);
  Q_INIT_RESOURCE(qtconf);
  Q_INIT_RESOURCE(qcodeeditor_resources);
#if defined(__APPLE__)
  Q_INIT_RESOURCE(fonts_macos);
#else
  Q_INIT_RESOURCE(fonts);
#endif
#endif

  if(QString file = QCoreApplication::applicationDirPath() + "/resources.rcc";
     QFile::exists(file))
  {
    QResource::registerResource(file);
  }
}

namespace score
{
void loadApplicationResources()
{
  // Resources are process-wide; fonts belong to each QApplication lifetime.
  static const bool resourcesLoaded = [] {
    loadResources();
    return true;
  }();
  (void)resourcesLoaded;
  registerApplicationFonts();
}

ApplicationInterface* ApplicationInterface::m_instance;
ApplicationInterface::~ApplicationInterface() = default;

ApplicationInterface::ApplicationInterface()
{
  qRegisterMetaType<QModelIndex>();
  qRegisterMetaType<ObjectIdentifierVector>("ObjectIdentifierVector");
  qRegisterMetaType<Selection>("Selection");
  qRegisterMetaType<Id<score::DocumentModel>>("Id<DocumentModel>");
  qRegisterMetaType<QVector<int>>();
  qRegisterMetaType<QPair<QString, QString>>();
}

ApplicationInterface& ApplicationInterface::instance()
{
  return *m_instance;
}

GUIApplicationInterface& GUIApplicationInterface::instance()
{
  return *static_cast<GUIApplicationInterface*>(ApplicationInterface::m_instance);
}

GUIApplicationInterface::~GUIApplicationInterface() { }

void GUIApplicationInterface::showStartScreen() { }

static void loadDefaultPlugins(
    const score::GUIApplicationContext& ctx, score::GUIApplicationRegistrar& r,
    score::Settings& settings, score::Presenter& presenter)
{
  using namespace score;
  r.registerFactory(std::make_unique<DocumentDelegateList>());
  r.registerFactory(std::make_unique<ValidityCheckerList>());
  r.registerFactory(std::make_unique<BackgroundRendererList>());
#if defined(SCORE_SERIALIZABLE_COMPONENTS)
  r.registerFactory(std::make_unique<SerializableComponentFactoryList>());
#endif
  r.registerFactory(std::make_unique<ObjectEditorList>());
  auto panels = std::make_unique<PanelDelegateFactoryList>();
  panels->insert(std::make_unique<UndoPanelDelegateFactory>());
  panels->insert(std::make_unique<MessagesPanelDelegateFactory>());
  r.registerFactory(std::move(panels));
  auto docplugins = std::make_unique<DocumentPluginFactoryList>();
  docplugins->insert(std::make_unique<ProjectInfo::Factory>());
  r.registerFactory(std::move(docplugins));
  r.registerFactory(std::make_unique<SettingsDelegateFactoryList>());

  r.registerGUIApplicationPlugin(new CoreApplicationPlugin{ctx, presenter});

  if(bool(presenter.view()))
    r.registerGUIApplicationPlugin(new UndoApplicationPlugin{ctx});
}

void GUIApplicationInterface::loadPluginData(
    score::Settings& settings, score::Presenter& presenter)
{
  auto& ctx = presenter.applicationContext();
  score::GUIApplicationRegistrar registrar{
      presenter.components(), ctx, presenter.menuManager(), presenter.toolbarManager(),
      presenter.actionManager()};
  loadDefaultPlugins(ctx, registrar, settings, presenter);

  score::PluginLoader::loadPlugins(registrar, ctx);

  // Now rehash our various hash tables
  presenter.optimize();

  // Load the settings
  QSettings s;
  for(auto& elt : ctx.interfaces<score::SettingsDelegateFactoryList>())
  {
    PluginLocaleGuard guard;
    settings.setupSettingsPlugin(s, ctx, elt);
  }

  if(presenter.view())
  {
    presenter.setupGUI();
  }
  PluginLoader::initializePlugins(ctx.applicationPlugins());
  PluginLoader::initializePlugins(ctx.guiApplicationPlugins());

  if(presenter.view())
  {
    for(auto& panel_fac : ctx.interfaces<score::PanelDelegateFactoryList>())
    {
      PluginLocaleGuard guard;
      registrar.registerPanel(panel_fac);
    }

    auto& panels = registrar.components().panels;
    std::ranges::sort(panels, {}, [](const auto& panel) {
      PluginLocaleGuard guard;
      return panel->defaultPanelStatus().priority;
    });

    for(auto it = panels.rbegin(); it != panels.rend(); ++it)
    {
      PluginLocaleGuard guard;
      presenter.view()->setupPanel((*it).get());
    }
    PluginLocaleGuard guard;
    presenter.view()->allPanelsAdded();
  }
}

void GUIApplicationInterface::registerPlugin(Plugin_QtInterface& p)
{
  // Runtime (e.g. JIT) plug-ins are constructed outside loadPlugin().
  ApplicationLocale::restore();
  PluginLocaleGuard registration;
  auto plugin = &p;
  auto presenter = qApp->findChild<score::Presenter*>();
  if(!presenter)
    return;
  auto& components = presenter->components();
  auto& context = this->context();

  score::GUIApplicationRegistrar registrar{
      presenter->components(), context, presenter->menuManager(),
      presenter->toolbarManager(), presenter->actionManager()};

  if(auto i = dynamic_cast<score::FactoryList_QtInterface*>(plugin))
  {
    PluginLocaleGuard guard;
    for(auto&& elt : i->factoryFamilies())
    {
      registrar.registerFactory(std::move(elt));
    }
  }

  std::vector<score::ApplicationPlugin*> ap;
  std::vector<score::GUIApplicationPlugin*> gap;
  if(auto i = dynamic_cast<score::ApplicationPlugin_QtInterface*>(plugin))
  {
    if(auto plug = invokePlugin([&] { return i->make_applicationPlugin(context); }))
    {
      ap.push_back(plug);
      registrar.registerApplicationPlugin(plug);
    }

    if(auto plug = invokePlugin([&] { return i->make_guiApplicationPlugin(context); }))
    {
      PluginLocaleGuard guard;
      gap.push_back(plug);
      registrar.registerGUIApplicationPlugin(plug);
    }
  }

  if(auto commands_plugin = dynamic_cast<score::CommandFactory_QtInterface*>(plugin))
  {
    PluginLocaleGuard guard;
    auto [key, cmds] = commands_plugin->make_commands();
    registrar.registerCommands(key, std::move(cmds));
  }

  ossia::small_vector<score::InterfaceBase*, 8> settings_ifaces;
  ossia::small_vector<score::InterfaceBase*, 8> panels_ifaces;
  if(auto factories_plugin = dynamic_cast<score::FactoryInterface_QtInterface*>(plugin))
  {
    for(auto& factory_family : registrar.components().factories)
    {
      ossia::small_vector<score::InterfaceBase*, 8> ifaces;
      const score::ApplicationContext& base_ctx = context;
      // Register core factories
      for(auto* new_factory : invokePlugin([&] {
            return factories_plugin->factories(base_ctx, factory_family.first);
          }))
      {
        ifaces.push_back(new_factory);
        factory_family.second->insert(std::unique_ptr<InterfaceBase>(new_factory));
      }

      // Register GUI factories
      for(auto* new_factory : invokePlugin([&] {
            return factories_plugin->guiFactories(context, factory_family.first);
          }))
      {
        ifaces.push_back(new_factory);
        factory_family.second->insert(std::unique_ptr<InterfaceBase>(new_factory));
      }

      if(dynamic_cast<score::SettingsDelegateFactoryList*>(factory_family.second.get()))
      {
        settings_ifaces = std::move(ifaces);
      }
      else if(dynamic_cast<score::PanelDelegateFactoryList*>(
                  factory_family.second.get()))
      {
        panels_ifaces = std::move(ifaces);
      }
    }
  }

  PluginLoader::initializePlugins(ap);
  PluginLoader::initializePlugins(gap);

  QSettings s;
  auto& settings = presenter->settings();
  for(auto& elt : settings_ifaces)
  {
    auto set = dynamic_cast<score::SettingsDelegateFactory*>(elt);
    SCORE_ASSERT(set);
    PluginLocaleGuard guard;
    settings.setupSettingsPlugin(s, context, *set);
  }

  if(presenter->view())
  {
    for(auto& panel_fac : panels_ifaces)
    {
      PluginLocaleGuard guard;
      auto* factory = static_cast<score::PanelDelegateFactory*>(panel_fac);
      auto p = invokePlugin([&] { return factory->make(context); });
      // A factory may decline (missing hardware, headless environment); a
      // null panel in the list crashes every later panels() iteration.
      if(!p)
      {
        qWarning() << "loadPluginData: panel factory made no panel:"
                   << typeid(*panel_fac).name();
        continue;
      }
      p->setModel(std::nullopt); // TODO why not current document
      components.panels.push_back(std::move(p));
      presenter->view()->setupPanel(components.panels.back().get());
    }
  }
}

void GUIApplicationInterface::requestExit()
{
  // The presenter is gone in headless setups and during late teardown;
  // exit requests arriving then have nothing left to close.
  if(auto pres = qApp->findChild<score::Presenter*>())
    pres->exit();
}

void GUIApplicationInterface::forceExit()
{
  requestExit();
  QTimer::singleShot(500, [] { QCoreApplication::quit(); });
}

GUIApplicationContext::GUIApplicationContext(
    const ApplicationSettings& a, const ApplicationComponents& b, DocumentManager& c,
    MenuManager& d, ToolbarManager& e, ActionManager& f,
    const std::vector<std::unique_ptr<SettingsDelegateModel>>& g, QMainWindow* mw)
    : score::ApplicationContext{a, b, c, g}
    , docManager{c}
    , menus{d}
    , toolbars{e}
    , actions{f}
    , mainWindow{mw}
{
  if(auto win = qobject_cast<score::View*>(mw))
  {
    documentTabWidget = win->centralTabs;
  }
}

SCORE_LIB_BASE_EXPORT const ApplicationContext& AppContext()
{
  return ApplicationInterface::instance().context();
}

SCORE_LIB_BASE_EXPORT const GUIApplicationContext& GUIAppContext()
{
  return GUIApplicationInterface::instance().context();
}

SCORE_LIB_BASE_EXPORT const ApplicationComponents& AppComponents()
{
  return ApplicationInterface::instance().components();
}

#if defined(__EMSCRIPTEN__)
SCORE_LIB_BASE_EXPORT void reclaimMainWindowFocus()
{
  QMainWindow* mw = GUIAppContext().mainWindow;
  if(!mw || mw->isActiveWindow())
    return;

  mw->activateWindow();
  mw->raise();
  QWindowSystemInterface::flushWindowSystemEvents();
}
#endif
}
