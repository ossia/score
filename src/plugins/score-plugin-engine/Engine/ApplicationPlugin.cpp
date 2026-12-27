//// This is an open source non-commercial project. Dear PVS-Studio, please
/// check / it. PVS-Studio Static Code Analyzer for C, C++ and C#:
/// http://www.viva64.com
#include "ApplicationPlugin.hpp"

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Settings/ExplorerModel.hpp>

#include <Scenario/Application/Menus/TransportDisplay.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Inspector/Interval/SpeedSlider.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <LocalTree/Device/LocalProtocolFactory.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <LocalTree/ReferencesDialog.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/actions/MenuManager.hpp>

#include <QMenu>
#include <score/actions/ToolbarManager.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPluginCreator.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <Process/ApplicationPlugin.hpp>
#include <Magnetism/MagnetismAdjuster.hpp>
#include <core/application/ApplicationInterface.hpp>
#include <core/application/ApplicationSettings.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia-qt/invoke.hpp>

#include <QCommandLineParser>
#include <QLabel>
#include <QMainWindow>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>

#include <wobjectimpl.h>

namespace Engine
{
ApplicationPlugin::ApplicationPlugin(const score::GUIApplicationContext& ctx)
    : score::GUIApplicationPlugin{ctx}
    , m_playActions{*this, ctx}
    , m_execution{ctx}
{
  if(ctx.applicationSettings.gui)
  {
    auto& ctrl = ctx
            .applicationPlugin<Process::ApplicationPlugin>();
    m_playActions.setupContextMenu(ctrl.layerContextMenuRegistrar());
  }

  {
    // Command-line options for the local device tree default ports.
    // CLI flag wins, then $SCORE_LOCAL_{OSC,WS}_PORT, then 6666 / 9999.
    QCommandLineParser parser;

    QCommandLineOption osc_port_opt(
        "local-osc-port",
        QCoreApplication::translate("engine", "Local device tree OSC port"), "port");
    parser.addOption(osc_port_opt);
    QCommandLineOption ws_port_opt(
        "local-ws-port",
        QCoreApplication::translate("engine", "Local device tree WebSocket port"),
        "port");
    parser.addOption(ws_port_opt);

    parser.parse(ctx.applicationSettings.arguments);

    using Protocols::LocalProtocolFactory;
    if(parser.isSet(osc_port_opt))
      LocalProtocolFactory::defaultOscPort = parser.value(osc_port_opt).toInt();
    else if(qEnvironmentVariableIsSet("SCORE_LOCAL_OSC_PORT"))
      LocalProtocolFactory::defaultOscPort
          = qEnvironmentVariableIntValue("SCORE_LOCAL_OSC_PORT");

    if(parser.isSet(ws_port_opt))
      LocalProtocolFactory::defaultWsPort = parser.value(ws_port_opt).toInt();
    else if(qEnvironmentVariableIsSet("SCORE_LOCAL_WS_PORT"))
      LocalProtocolFactory::defaultWsPort
          = qEnvironmentVariableIntValue("SCORE_LOCAL_WS_PORT");
  }
}

ApplicationPlugin::~ApplicationPlugin()
{
  // The scenarios playing should already have been stopped by virtue of
  // aboutToClose.
}

void ApplicationPlugin::afterStartup()
{
  if(!context.documents.documents().empty())
  {
    if(context.applicationSettings.autoplay)
    {
      // TODO what happens if we load multiple documents ?
      QTimer::singleShot(
          (1 + context.applicationSettings.waitAfterLoad) * 1000, &m_execution,
          [this] { m_execution.request_play_local(true); });
    }
  }
}

void ApplicationPlugin::initialize()
{
  // Update the clock widget
  // See TransportActions::makeGUIElements
  auto& toolbars = this->context.toolbars.get();
  auto transport_toolbar = toolbars.find(StringKey<score::Toolbar>("Transport"));
  if(transport_toolbar != toolbars.end())
  {
    const auto& tb = transport_toolbar->second.toolbar();
    if(tb)
    {
      auto cld = tb->children();
      if(!cld.empty())
      {
        if(auto display = dynamic_cast<Scenario::TransportDisplay*>(
               tb->findChild<QWidget*>("TimeLabel")))
          setupTimingWidget(display);

        // By its name: other plug-ins add their buttons after it
        m_speedSlider
            = dynamic_cast<Scenario::SpeedWidget*>(tb->findChild<QWidget*>("SpeedSlider"));
      }
    }
  }

  if(m_musicalAct)
  {
    auto& settings = this->context.settings<Scenario::Settings::Model>();
    m_musicalAct->setChecked(settings.getMeasureBars());

    score::setGlobalTimeMode(
        settings.getMeasureBars() ? score::TimeMode::Bars : score::TimeMode::Seconds);

    connect(m_musicalAct, &QAction::toggled, this, [this](bool ok) {
      auto& settings = this->context.settings<Scenario::Settings::Model>();
      settings.setMeasureBars(ok);
      settings.setMagneticMeasures(ok);
      score::setGlobalTimeMode(ok ? score::TimeMode::Bars : score::TimeMode::Seconds);

      //if (auto doc = this->currentDocument())
      //{
      //  auto& mod = doc->model().modelDelegate();
      //  auto scenar = dynamic_cast<Scenario::ScenarioDocumentModel*>(&mod);
      //  if (scenar)
      //  {
      //    auto& itv = scenar->baseInterval();
      //    itv.setHasTimeSignature(ok);
      //  }
      //}
    });
  }

  if(m_magnetismAct)
  {
    auto& settings = this->context.settings<Scenario::Settings::Model>();
    // The list of interfaces is only read elsewhere
    auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
        this->context.interfaces<Process::MagnetismAdjuster>());
    ::bind(
        settings, Scenario::Settings::Model::p_Magnetism{}, this,
        [act = m_magnetismAct, &magnetism](bool on) {
      act->setChecked(on);
      magnetism.setEnabled(on);
    });
    connect(m_magnetismAct, &QAction::toggled, this, [&settings](bool on) {
      settings.setMagnetism(on);
    });
  }

  m_execution.init_transport();
}

QWidget* ApplicationPlugin::setupTimingWidget(Scenario::TransportDisplay* display)
{
  score::setHelp(
      display, tr("Elapsed time since the beginning of playback.\nClick for the "
                  "musical mode, the metronome and the count-in."));

  auto& settings = this->context.settings<Scenario::Settings::Model>();
  display->setMusical(settings.getMeasureBars());
  con(settings, &Scenario::Settings::Model::MeasureBarsChanged, display,
      [display](bool musical) { display->setMusical(musical); });

  connect(&execution_ui_clock_timer, &QTimer::timeout, display, [this, display] {
    display->setPosition(
        m_execution.execution_time(), m_execution.execution_interval(),
        m_execution.has_execution());
  });
  execution_ui_clock_timer.start(1000 / 20);
  return display;
}

score::GUIElements ApplicationPlugin::makeGUIElements()
{
  GUIElements e;

  auto& toolbars = e.toolbars;

  toolbars.reserve(4);

  // The toolbar with the interval controls
  {
    auto ui_toolbar = new QToolBar(tr("Interval"));
    toolbars.emplace_back(
        ui_toolbar, StringKey<score::Toolbar>("UISetup"), Qt::NoToolBarArea, 10);

    {
      m_musicalAct = new QAction{tr("Enable musical mode"), this};
      m_musicalAct->setCheckable(true);
      score::setHelp(
          m_musicalAct, tr("Bars and beats rather than seconds, in every document: the "
                           "time display, the rulers and the snapping"));
      setIcons(
          m_musicalAct, QStringLiteral(":/icons/music_on.png"),
          QStringLiteral(":/icons/music_hover.png"),
          QStringLiteral(":/icons/music_off.png"),
          QStringLiteral(":/icons/music_disabled.png"));

      ui_toolbar->addAction(m_musicalAct);
      // Also with the bars and beats it switches, in the menu of the
      // transport's time display, first
      auto& entries = Scenario::TransportDisplay::menuEntries();
      entries.insert(entries.begin(), [act = m_musicalAct](QMenu& menu) {
        menu.addAction(act);
        menu.addSeparator();
      });
      // Bars and beats: the timeline's, and the nodes' that follow the tempo
      score::setShownInViews(m_musicalAct, (1u << 0) | (1u << 1));
    }

    {
      m_magnetismAct = new QAction{tr("Enable magnetism"), this};
      m_magnetismAct->setObjectName(QStringLiteral("Magnetism"));
      m_magnetismAct->setCheckable(true);
      score::setHelp(
          m_magnetismAct,
          tr("What is moved or resized in time goes to what is close: the bars and beats, "
             "syncs, markers and clips.\nWhile it is on, Ctrl held during the move does "
             "without."));
      setIcons(
          m_magnetismAct, QStringLiteral(":/icons/magnet_on.png"),
          QStringLiteral(":/icons/magnet_hover.png"),
          QStringLiteral(":/icons/magnet_off.png"),
          QStringLiteral(":/icons/magnet_disabled.png"));
      ui_toolbar->addAction(m_magnetismAct);
      // The notes, curves and clips of nodes too
      score::setShownInViews(m_magnetismAct, (1u << 0) | (1u << 1));
    }

    {
      auto show_cables_act = context.actions.action<Actions::ShowCables>();
      ui_toolbar->addAction(show_cables_act.action());
      // Cables and ports, in the timeline and the nodes
      score::setShownInViews(show_cables_act.action(), (1u << 0) | (1u << 1));
    }
  }

  {
    auto act = new QAction{tr("Broken references..."), this};
    score::setHelp(act, tr("List the addresses of the document that point at nothing"));
    connect(act, &QAction::triggered, this, [this] {
      if(!m_references)
      {
        m_references = new LocalTree::ReferencesDialog{context, context.mainWindow};
        m_references->setAttribute(Qt::WA_DeleteOnClose);
        m_references->setDocument(
            currentDocument() ? &currentDocument()->context() : nullptr);
      }
      m_references->show();
      m_references->raise();
      m_references->activateWindow();
    });
    context.menus.get().at(score::Menus::Windows()).menu()->addAction(act);
  }

  return e;
}

void ApplicationPlugin::on_initDocument(score::Document& doc)
{
  score::addDocumentPlugin<LocalTree::DocumentPlugin>(doc);
}

void ApplicationPlugin::on_createdDocument(score::Document& doc)
{
  LocalTree::DocumentPlugin* lt = doc.context().findPlugin<LocalTree::DocumentPlugin>();
  if(lt)
  {
    lt->init();
    initLocalTreeNodes(*lt);
  }
  score::addDocumentPlugin<Execution::DocumentPlugin>(doc);
  if(lt)
    lt->connectToStop();
}

void ApplicationPlugin::on_documentChanged(
    score::Document* olddoc, score::Document* newdoc)
{
  if(m_references)
    m_references->setDocument(newdoc ? &newdoc->context() : nullptr);
  if(olddoc)
  {
    // Disable the local tree for this document by removing
    // the node temporarily
    /*
    auto& doc_plugin = olddoc->context().plugin<DeviceDocumentPlugin>();
    doc_plugin.setConnection(false);
    */

    if(m_speedSlider)
      m_speedSlider->unsetInterval();
    // TODO check whether the widget gets deleted
  }

  if(newdoc)
  {
    // Enable the local tree for this document.

    /*
    auto& doc_plugin = newdoc->context().plugin<DeviceDocumentPlugin>();
    doc_plugin.setConnection(true);
    */

    // Setup speed toolbar
    auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*newdoc);

    if(context.applicationSettings.gui)
    {
      if(m_speedSlider)
        m_speedSlider->setInterval(root.baseInterval(), newdoc->context());
    }

    // Setup audio & devices
    auto& doc_plugin = newdoc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* set = newdoc->context().findPlugin<Explorer::ProjectSettings::Model>();
    if(set)
    {
      if(set->getReconnectOnStart())
      {
        auto& list = doc_plugin.list();
        list.apply([&](Device::DeviceInterface& dev) {
          if(&dev != list.audioDevice() && &dev != list.localDevice())
            dev.reconnect();
        });

        if(set->getRefreshOnStart())
        {
          list.apply([&](Device::DeviceInterface& dev) {
            if(&dev != list.audioDevice() && &dev != list.localDevice())
              if(dev.connected())
              {
                auto old_name = dev.name();
                auto new_node = dev.refresh();

                auto& explorer = doc_plugin.explorer();
                const auto& cld = explorer.rootNode().children();
                for(auto it = cld.begin(); it != cld.end(); ++it)
                {
                  auto ds = it->get<Device::DeviceSettings>();
                  if(ds.name == old_name)
                  {
                    explorer.removeNode(it);
                    break;
                  }
                }

                explorer.addDevice(std::move(new_node));
              }
          });
        }
      }
    }
  }
}

void ApplicationPlugin::prepareNewDocument()
{
  execution().request_stop();
  // TODO what if JACK is stuck? force-stop after some time ?
}

void ApplicationPlugin::initLocalTreeNodes(LocalTree::DocumentPlugin& lt)
{
  auto& root = lt.device().get_root_node();
  // Not once the document closes, which can then outlive this plug-in
  const auto acts = lt.acts();

  {
    auto n = root.create_child("running");
    auto p = n->create_parameter(ossia::val_type::BOOL);
    p->set_value(false);
    p->set_access(ossia::access_mode::GET);

    connect(
        &execution(), &Execution::ExecutionController::playStarted, &lt,
        [p] { p->push_value(true); });
    connect(
        &execution(), &Execution::ExecutionController::playStopped, &lt,
        [p] { p->push_value(false); });
  }
  {
    auto local_play_node = root.create_child("play");
    auto local_play_address = local_play_node->create_parameter(ossia::val_type::BOOL);
    local_play_address->set_value(bool{false});
    local_play_address->set_access(ossia::access_mode::SET);
    local_play_address->add_callback([this, acts](const ossia::value& v) {
      if(!acts->load(std::memory_order_acquire))
        return;
      ossia::qt::run_async(this, [this, v] {
        if(auto val = v.target<bool>())
        {
          execution().request_play_from_localtree(*val);
        }
      });
    });
  }

  {
    auto local_play_node = root.create_child("global_play");
    auto local_play_address = local_play_node->create_parameter(ossia::val_type::BOOL);
    local_play_address->set_value(bool{false});
    local_play_address->set_access(ossia::access_mode::SET);
    local_play_address->add_callback([this, acts](const ossia::value& v) {
      if(!acts->load(std::memory_order_acquire))
        return;
      ossia::qt::run_async(this, [this, v] {
        if(auto val = v.target<bool>())
        {
          execution().request_play_global_from_localtree(*val);
        }
      });
    });
  }

  {
    auto local_transport_node = root.create_child("transport");
    auto local_transport_address
        = local_transport_node->create_parameter(ossia::val_type::FLOAT);
    local_transport_address->set_value(bool{false});
    local_transport_address->set_access(ossia::access_mode::SET);
    local_transport_address->set_unit(ossia::millisecond_u{});
    local_transport_address->add_callback([this, acts](const ossia::value& v) {
      if(!acts->load(std::memory_order_acquire))
        return;
      ossia::qt::run_async(this, [this, v] {
        execution().request_transport_from_localtree(
            TimeVal::fromMsecs(ossia::convert<float>(v)));
      });
    });
  }

  {
    auto local_stop_node = root.create_child("stop");
    auto local_stop_address
        = local_stop_node->create_parameter(ossia::val_type::IMPULSE);
    local_stop_address->set_value(ossia::impulse{});
    local_stop_address->set_access(ossia::access_mode::SET);
    local_stop_address->add_callback([this, acts](const ossia::value&) {
      if(!acts->load(std::memory_order_acquire))
        return;
      ossia::qt::run_async(this, [this] { execution().request_stop_from_localtree(); });
    });
  }

  {
    auto local_stop_node = root.create_child("reinit");
    auto local_stop_address
        = local_stop_node->create_parameter(ossia::val_type::IMPULSE);
    local_stop_address->set_value(ossia::impulse{});
    local_stop_address->set_access(ossia::access_mode::SET);
    local_stop_address->add_callback([this, acts](const ossia::value&) {
      if(!acts->load(std::memory_order_acquire))
        return;
      ossia::qt::run_async(
          this, [this] { execution().request_reinitialize_from_localtree(); });
    });
  }
  {
    auto node = root.create_child("exit");
    auto address = node->create_parameter(ossia::val_type::STRING);
    address->set_value(std::string{});
    address->set_access(ossia::access_mode::SET);
    address->add_callback([this, acts](const ossia::value& v) {
      if(!acts->load(std::memory_order_acquire))
        return;
      bool force = ossia::convert<std::string>(v) == "force";
      ossia::qt::run_async(this, [this, force] {
        execution().request_stop_from_localtree();

        QTimer::singleShot(500, [force] {
          if(force)
          {
            for(auto& doc : score::GUIAppContext().docManager.documents())
            {
              doc->commandStack().markCurrentIndexAsSaved();
            }
          }

          score::GUIApplicationInterface::instance().forceExit();
        });
      });
    });
  }

  {
    auto node = root.create_child("document");
    auto address = node->create_parameter(ossia::val_type::INT);
    address->set_value(0);
    address->set_access(ossia::access_mode::BI);
    address->add_callback([this, acts](const ossia::value& v) {
      if(!acts->load(std::memory_order_acquire))
        return;
      int val = v.get<int>();
      ossia::qt::run_async(this, [this, val] {
        if(context.applicationSettings.gui)
        {
          QTabWidget* docs = context.mainWindow->centralWidget()->findChild<QTabWidget*>(
              "Documents", Qt::FindDirectChildrenOnly);
          SCORE_ASSERT(docs);
          if(docs)
          {
            docs->setCurrentIndex(std::clamp(val, 0, docs->count() - 1));
          }
        }
      });
    });
  }

  {
    auto node = root.create_child("reconnect");
    auto address = node->create_parameter(ossia::val_type::STRING);
    address->set_value("");
    address->set_access(ossia::access_mode::BI);
    address->add_callback([this, acts](const ossia::value& v) {
      if(!acts->load(std::memory_order_acquire))
        return;
      auto val = QString::fromStdString(v.get<std::string>());
      ossia::qt::run_async(this, [this, device = std::move(val)] {
        auto doc = currentDocument();
        if(!doc)
          return;

        auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
        plug.reconnect(device);
      });
    });
  }
// FIXME
#if 0
  {
    auto settings = root.create_child("settings");
    auto audio = settings->create_child("audio");
    {
      {
        auto node = audio->create_child("backend");
        auto address = node->create_parameter(ossia::val_type::STRING);
        address->add_callback([&](const ossia::value& v) {
          QString val = QString::fromStdString(v.get<std::string>());
          ossia::qt::run_async(this, [this, val] {
            auto& set = score::AppContext().settings<Audio::Settings::Model>();
          });
        });
      }

      {
        auto node = audio->create_child("buffer_size");
        auto address = node->create_parameter(ossia::val_type::INT);
        address->add_callback([&](const ossia::value& v) {
          int val = v.get<int>();
          ossia::qt::run_async(this, [this, val] {
            auto& set = score::AppContext().settings<Audio::Settings::Model>();
            set.setBufferSize(val);
          });
        });
      }

      {
        auto node = audio->create_child("rate");
        auto address = node->create_parameter(ossia::val_type::INT);
        address->add_callback([&](const ossia::value& v) {
          int val = v.get<int>();
          ossia::qt::run_async(this, [this, val] {
            auto& set = score::AppContext().settings<Audio::Settings::Model>();
            set.setRate(val);
          });
        });
      }
    }
  }
#endif
}
}
