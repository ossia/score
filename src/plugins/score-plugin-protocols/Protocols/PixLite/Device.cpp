// SPDX-License-Identifier: MIT
#include "Device.hpp"

#include "Settings.hpp"

#include <ossia/network/base/parameter.hpp>
#include <ossia/network/base/protocol.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>

#include <wobjectimpl.h>

#include <mutex>
#include <tuple>
#include <vector>

W_OBJECT_IMPL(PixLite::Device)

namespace PixLite
{
// The engine thread reserves a cue under the mailbox lock. Only the editor
// thread touches the client. Never replay a delayed cue in a new session.
// The engine may retain an old ossia device after the editor removes it. An old
// mailbox is deactivated before destroying its QObject receiver or rebuilding.
struct Mailbox
{
  std::mutex mutex;
  Device* receiver{};
  bool queued{};
  bool rejectionQueued{};
  bool disconnectQueued{};
  bool ready{};
  bool busy{};
  bool waitableRead{};
  bool fresh{};
  quint64 epoch{};
  QString scene;
  QString playlist;
};

namespace
{
class Protocol final : public ossia::net::protocol_base
{
public:
  explicit Protocol(std::shared_ptr<Mailbox> mailbox)
      : m_mailbox{std::move(mailbox)}
  {
  }
  void route(const ossia::net::parameter_base* parameter, QString path, bool output)
  {
    m_routes.emplace_back(parameter, std::move(path), output);
  }
  bool pull(ossia::net::parameter_base&) override { return false; }
  bool push_raw(const ossia::net::full_parameter_data&) override { return false; }
  bool observe(ossia::net::parameter_base&, bool) override { return true; }
  bool update(ossia::net::node_base&) override { return true; }
  bool
  push(const ossia::net::parameter_base& parameter, const ossia::value& value) override
  {
    for(const auto& [target, path, output] : m_routes)
    {
      if(target != &parameter)
        continue;
      const auto mailbox = m_mailbox;
      std::lock_guard lock{mailbox->mutex};
      if(!mailbox->receiver)
        return false;
      if(value.get_type() != parameter.get_value_type()
         || ((path == "/shows/cue_scene" || path == "/shows/cue_playlist")
             && value.get<std::string>().empty()))
        return false;
      const auto epoch = mailbox->epoch;
      if(path == "/connection/disconnect" && mailbox->queued)
      {
        // Cancellation must remain reachable during the bounded read wait.
        // Reserve at most one cancellation event, independently of the cue.
        if(mailbox->disconnectQueued)
          return false;
        mailbox->disconnectQueued = true;
        const bool accepted
            = QMetaObject::invokeMethod(mailbox->receiver, [mailbox, epoch] {
          Device* receiver{};
          {
            std::lock_guard guard{mailbox->mutex};
            if(mailbox->epoch == epoch)
              receiver = mailbox->receiver;
          }
          if(receiver)
            receiver->dispatch(
                "/connection/disconnect", ossia::impulse{}, epoch, {}, false, {});
          std::lock_guard guard{mailbox->mutex};
          mailbox->disconnectQueued = false;
        }, Qt::QueuedConnection);
        if(!accepted)
          mailbox->disconnectQueued = false;
        return accepted;
      }
      const bool requiresMedia = output && path.startsWith("/shows/");
      if(mailbox->queued
         || (output && (!mailbox->ready || (mailbox->busy && !mailbox->waitableRead)))
         || (requiresMedia && !mailbox->fresh))
      {
        // Bound rejection feedback as well as accepted work. A burst of cues
        // must not create an unbounded GUI event queue.
        if(!mailbox->rejectionQueued)
        {
          mailbox->rejectionQueued = true;
          const auto reason
              = output && !mailbox->ready
                    ? QStringLiteral(
                          "Command not sent. Connect to the controller first.")
                : requiresMedia && !mailbox->fresh
                    ? QStringLiteral("Show not sent. Refresh the show catalogue first.")
                    : QStringLiteral(
                          "Device busy. Message ignored; no command was queued.");
          const bool notified
              = QMetaObject::invokeMethod(mailbox->receiver, [mailbox, epoch, reason] {
            Device* receiver{};
            {
              std::lock_guard guard{mailbox->mutex};
              if(mailbox->epoch == epoch)
                receiver = mailbox->receiver;
              mailbox->rejectionQueued = false;
            }
            if(receiver)
              receiver->reject(reason);
          }, Qt::QueuedConnection);
          if(!notified)
            mailbox->rejectionQueued = false;
        }
        return false;
      }
      mailbox->queued = true;
      const auto deadline = Device::CueClock::now() + Device::cueLifetime;
      const auto prepared
          = path == "/shows/play_playlist" ? mailbox->playlist : mailbox->scene;
      const bool accepted = QMetaObject::invokeMethod(
          mailbox->receiver, [mailbox, path, value, epoch, prepared, output, deadline] {
        Device* receiver{};
        {
          std::lock_guard guard{mailbox->mutex};
          receiver = mailbox->receiver;
        }
        if(receiver
           && receiver->dispatch(path, value, epoch, prepared, output, deadline))
          return; // The bounded read wait retains this reservation.
        // Dispatch updates the mirrored busy state synchronously. Keep this
        // reservation until then so another cue cannot slip into the gap.
        std::lock_guard guard{mailbox->mutex};
        mailbox->queued = false;
      }, Qt::QueuedConnection);
      if(!accepted)
        mailbox->queued = false;
      return accepted;
    }
    return false;
  }

private:
  std::shared_ptr<Mailbox> m_mailbox;
  std::vector<std::tuple<const ossia::net::parameter_base*, QString, bool>> m_routes;
};
}

Device::Device(const ::Device::DeviceSettings& settings)
    : OwningDeviceInterface{settings}
    , m_client{this}
    , m_waitTimer{this}
{
  m_capas.canAddNode = false;
  m_capas.canRemoveNode = false;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canRefreshTree = true;
  m_capas.canRefreshValue = false;
  m_waitTimer.setSingleShot(true);
  m_waitTimer.setTimerType(Qt::PreciseTimer);
  connect(&m_waitTimer, &QTimer::timeout, this, &Device::tryWaitingCue);
  connect(&m_client, &Client::changed, this, [this] {
    const QPointer<Device> alive{this};
    updateFeedback();
    if(alive)
      tryWaitingCue();
  });
  connect(&m_client, &Client::selectionChanged, this, [this] {
    // Local preparation belongs in the saved Explorer model even in player
    // mode, where DeviceInterface intentionally disables ordinary listeners.
    const QPointer<Device> alive{this};
    reportUnobservedValue(
        State::Address{name(), {"shows", "scene"}},
        m_client.preparedScene().toStdString());
    if(!alive)
      return;
    reportUnobservedValue(
        State::Address{name(), {"shows", "playlist"}},
        m_client.preparedPlaylist().toStdString());
  });
}

Device::~Device()
{
  disconnect();
}

void Device::disconnect()
{
  m_waitTimer.stop();
  m_waiting.reset();
  if(m_mailbox)
  {
    std::lock_guard lock{m_mailbox->mutex};
    m_mailbox->receiver = nullptr;
  }
  m_parameters.clear();
  m_client.disconnectFrom();
  OwningDeviceInterface::disconnect();
  m_mailbox.reset();
}

bool Device::reconnect()
{
  disconnect();
  m_mailbox = std::make_shared<Mailbox>();
  m_mailbox->receiver = this;
  auto protocol = std::make_unique<Protocol>(m_mailbox);
  auto* routes = protocol.get();
  m_dev = std::make_shared<ossia::net::generic_device>(
      std::move(protocol), name().toStdString());
  const auto add
      = [this, routes](
            const QString& path, ossia::val_type type, ossia::access_mode access,
            const ossia::value& initial, bool output = false) {
    auto* node
        = ::Device::createNodeFromPath(path.split('/', Qt::SkipEmptyParts), *m_dev);
    auto* parameter = node->create_parameter(type);
    parameter->set_access(access);
    parameter->set_repetition_filter(ossia::repetition_filter::OFF);
    parameter->set_value(initial);
    m_parameters.insert(path, parameter);
    if(access != ossia::access_mode::GET)
      routes->route(parameter, path, output);
  };
  add("/connection/connect", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{});
  add("/connection/disconnect", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{});
  add("/connection/ready", ossia::val_type::BOOL, ossia::access_mode::GET, false);
  add("/connection/busy", ossia::val_type::BOOL, ossia::access_mode::GET, false);
  add("/connection/phase", ossia::val_type::STRING, ossia::access_mode::GET,
      std::string{"Disconnected"});
  add("/connection/error", ossia::val_type::STRING, ossia::access_mode::GET,
      std::string{});
  add("/state/refresh", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{});
  add("/state/mode", ossia::val_type::STRING, ossia::access_mode::GET, std::string{});
  add("/state/status", ossia::val_type::STRING, ossia::access_mode::GET,
      std::string{"{}"});
  add("/media/refresh", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{});
  add("/media/catalogue", ossia::val_type::STRING, ossia::access_mode::GET,
      std::string{"{}"});
  add("/media/fresh", ossia::val_type::BOOL, ossia::access_mode::GET, false);
  add("/shows/scene", ossia::val_type::STRING, ossia::access_mode::BI,
      m_client.preparedScene().toStdString());
  add("/shows/playlist", ossia::val_type::STRING, ossia::access_mode::BI,
      m_client.preparedPlaylist().toStdString());
  add("/shows/scene_available", ossia::val_type::BOOL, ossia::access_mode::GET, false);
  add("/shows/playlist_available", ossia::val_type::BOOL, ossia::access_mode::GET,
      false);
  add("/shows/play_scene", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/shows/cue_scene", ossia::val_type::STRING, ossia::access_mode::SET,
      std::string{}, true);
  add("/shows/play_playlist", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/shows/cue_playlist", ossia::val_type::STRING, ossia::access_mode::SET,
      std::string{}, true);
  add("/commands/delivery", ossia::val_type::STRING, ossia::access_mode::GET,
      std::string{"Idle"});
  add("/commands/file", ossia::val_type::STRING, ossia::access_mode::GET, std::string{});
  add("/commands/action", ossia::val_type::STRING, ossia::access_mode::GET,
      std::string{});
  add("/mode/live", ossia::val_type::IMPULSE, ossia::access_mode::SET, ossia::impulse{},
      true);
  add("/mode/blank", ossia::val_type::IMPULSE, ossia::access_mode::SET, ossia::impulse{},
      true);
  add("/mode/freeze", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/playback/pause", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/playback/resume", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/playback/restart_item", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/playback/previous_item", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/playback/next_item", ossia::val_type::IMPULSE, ossia::access_mode::SET,
      ossia::impulse{}, true);
  add("/playback/available", ossia::val_type::BOOL, ossia::access_mode::GET, false);
  add("/playback/playlist_available", ossia::val_type::BOOL, ossia::access_mode::GET,
      false);
  updateFeedback();
  deviceChanged(nullptr, m_dev.get());
  enableCallbacks();
  restoreListening();
  endpointChanged();
  return true;
}

::Device::Node Device::refresh()
{
  // Our namespace is fixed and local. The generic remote refresh clears value
  // callbacks, which would stop the Explorer cache observing preparation.
  return simple_refresh();
}

void Device::addNode(const ::Device::Node& node)
{
  // Score's file loader calls addNode for saved children. The tree is fixed:
  // only local preparation is restored, never saved feedback or command values.
  recreate(node);
}

void Device::recreate(const ::Device::Node& root)
{
  // Copy local preparation before notifying Explorer. Its observers can remove
  // the document tree or this device while applying the first selection.
  std::vector<std::pair<bool, QString>> selections;
  const auto visit
      = [&selections](auto&& self, const ::Device::Node& node, QString path) -> void {
    if(node.is<::Device::AddressSettings>())
    {
      const auto& address = node.get<::Device::AddressSettings>();
      path += '/' + address.name;
      if(address.value.get_type() == ossia::val_type::STRING)
      {
        const auto value = QString::fromStdString(address.value.get<std::string>());
        if(path == "/shows/scene" || path == "/shows/playlist")
          selections.emplace_back(path == "/shows/playlist", value);
      }
    }
    for(const auto& child : node.children())
      self(self, child, path);
  };
  visit(visit, root, {});
  const QPointer<Device> alive{this};
  for(const auto& [playlist, value] : selections)
  {
    if(playlist)
      m_client.preparePlaylist(value);
    else
      m_client.prepareScene(value);
    if(!alive)
      return;
  }
}

void Device::setupContextMenu(QMenu& menu) const
{
  if(!m_mailbox)
    return;

  auto* device = m_mailbox->receiver;
  const auto epoch = m_client.sessionEpoch();
  if(m_client.ready() || m_client.busy())
  {
    auto* action = menu.addAction(tr("Disconnect SHOWTime"));
    connect(action, &QAction::triggered, device, [device, epoch] {
      if(device->m_client.sessionEpoch() == epoch)
        device->m_client.disconnectFrom();
    });
    return;
  }

  auto* action = menu.addAction(tr("Connect to SHOWTime..."));
  connect(
      action, &QAction::triggered, device,
      [device, epoch, parent = menu.parentWidget()] {
    if(device->m_client.sessionEpoch() != epoch)
      return;

    // The menu closes before the user finishes typing. Tie the prompt to the
    // Explorer window and reject it if the device or session changes.
    auto* prompt = new QInputDialog{parent};
    prompt->setAttribute(Qt::WA_DeleteOnClose);
    prompt->setWindowTitle(tr("Connect to SHOWTime"));
    prompt->setLabelText(
        tr("%1\nOperator password (optional)\nUse HTTP only on a trusted network.")
            .arg(device->endpoint()));
    prompt->setTextEchoMode(QLineEdit::Password);
    prompt->setOkButtonText(tr("Connect"));
    connect(device, &QObject::destroyed, prompt, &QDialog::reject);
    connect(&device->m_client, &Client::changed, prompt, [device, epoch, prompt] {
      if(prompt->isVisible() && device->m_client.sessionEpoch() != epoch)
        prompt->reject();
    });
    connect(prompt, &QDialog::accepted, device, [device, epoch, prompt] {
      if(device->m_client.sessionEpoch() != epoch)
        return;
      auto password = prompt->textValue();
      prompt->setTextValue({});
      device->connectSession(std::move(password));
    });
    prompt->open();
  });
}

void Device::connectSession(QString password)
{
  const auto config = settings().deviceSpecificSettings.value<Settings>();
  m_client.connectTo(config.host, config.port, std::move(password));
}

QString Device::endpoint() const
{
  const auto config = settings().deviceSpecificSettings.value<Settings>();
  if(config.host.isEmpty())
    return {};
  return QStringLiteral("http://%1:%2").arg(config.host).arg(config.port);
}

bool Device::trigger(QString path)
{
  auto* parameter = m_parameters.value(path);
  if(!m_dev || !parameter || parameter->get_value_type() != ossia::val_type::IMPULSE
     || parameter->get_access() == ossia::access_mode::GET)
    return false;
  return m_dev->get_protocol().push(*parameter, ossia::impulse{});
}

void Device::reject(const QString& reason)
{
  if(m_waiting)
    m_waiting->rejection = reason;
  m_client.rejectCommand(reason);
}

void Device::clearCueValue(const QString& path)
{
  if(path != "/shows/cue_scene" && path != "/shows/cue_playlist")
    return;
  const QPointer<Device> alive{this};
  const State::Address address{
      name(), {"shows", path == "/shows/cue_scene" ? "cue_scene" : "cue_playlist"}};
  if(auto* parameter = m_parameters.value(path))
    parameter->set_value(std::string{});
  if(alive)
    reportUnobservedValue(address, std::string{});
}

void Device::releaseReservation()
{
  if(m_mailbox)
  {
    std::lock_guard guard{m_mailbox->mutex};
    m_mailbox->queued = false;
  }
}

bool Device::dispatch(
    const QString& path, const ossia::value& value, quint64 epoch,
    const QString& preparedShow, bool output, CueClock::time_point deadline)
{
  if(output && epoch == m_client.sessionEpoch())
  {
    if(CueClock::now() >= deadline)
    {
      const QPointer<Device> alive{this};
      clearCueValue(path);
      if(alive)
        reject(QStringLiteral("Cue not sent. Its local dispatch deadline expired."));
      return false;
    }
    if(m_client.canWaitForStatus())
    {
      m_waiting = WaitingCue{path, value, epoch, preparedShow, deadline, {}};
      tryWaitingCue();
      return true;
    }
  }
  perform(path, value, epoch, preparedShow);
  return false;
}

void Device::tryWaitingCue()
{
  if(!m_waiting)
    return;
  const auto now = CueClock::now();
  const bool sessionChanged
      = m_waiting->epoch != m_client.sessionEpoch() || !m_client.ready();
  if(!sessionChanged && now < m_waiting->deadline && m_client.canWaitForStatus())
  {
    if(!m_waitTimer.isActive())
      m_waitTimer.start(
          static_cast<int>(
              std::chrono::ceil<std::chrono::milliseconds>(m_waiting->deadline - now)
                  .count()));
    return;
  }
  auto cue = std::move(*m_waiting);
  m_waiting.reset();
  m_waitTimer.stop();
  const QPointer<Device> alive{this};
  if(sessionChanged || now >= cue.deadline || m_client.busy())
  {
    const auto reason
        = sessionChanged
              ? QStringLiteral("Cue not sent. The controller session changed. ")
                    + m_client.error()
              : QStringLiteral(
                    "Cue not sent. The status read did not finish within the local cue "
                    "deadline.");
    clearCueValue(cue.path);
    if(!alive)
      return;
    releaseReservation();
    reject(reason.trimmed());
    return;
  }
  // The read completed successfully. Revalidate against its new state, retaining
  // the original cue value and preparation rather than a later selection.
  perform(cue.path, cue.value, cue.epoch, cue.prepared);
  if(!alive)
    return;
  releaseReservation();
  if(!cue.rejection.isEmpty() && m_client.busy() && m_client.delivery() == "Sending")
    reject(cue.rejection);
}

void Device::perform(
    const QString& path, const ossia::value& value, quint64 epoch,
    const QString& preparedShow)
{
  if(value.get_type() == ossia::val_type::STRING
     && (path == "/shows/scene" || path == "/shows/playlist"))
  {
    const auto text = QString::fromStdString(value.get<std::string>());
    if(path == "/shows/scene")
      m_client.prepareScene(text);
    else if(path == "/shows/playlist")
      m_client.preparePlaylist(text);
    return;
  }
  if(epoch != m_client.sessionEpoch())
  {
    reject(QStringLiteral("Message discarded because the controller session changed."));
    return;
  }
  if((path == "/shows/cue_scene" || path == "/shows/cue_playlist")
     && value.get_type() == ossia::val_type::STRING)
  {
    // This address is an event payload, not saved local preparation.
    const QPointer<Device> alive{this};
    clearCueValue(path);
    if(!alive)
      return;
    const bool playlist = path == "/shows/cue_playlist";
    const auto file = QString::fromStdString(value.get<std::string>());
    if(playlist)
      m_client.playPlaylist(file);
    else
      m_client.playScene(file);
    return;
  }
  if(value.get_type() != ossia::val_type::IMPULSE)
    return;
  if(path == "/connection/connect")
    connectSession({});
  else if(path == "/connection/disconnect")
    m_client.disconnectFrom();
  else if(path == "/state/refresh")
    m_client.refreshStatus();
  else if(path == "/media/refresh")
    m_client.refreshMedia();
  else if(path == "/shows/play_scene")
    m_client.playScene(preparedShow);
  else if(path == "/shows/play_playlist")
    m_client.playPlaylist(preparedShow);
  else if(path == "/mode/live")
    m_client.setMode(Client::Mode::Live);
  else if(path == "/mode/blank")
    m_client.setMode(Client::Mode::Blank);
  else if(path == "/mode/freeze")
    m_client.setMode(Client::Mode::Freeze);
  else if(path == "/playback/pause")
    m_client.controlPlayback(Client::Playback::Pause);
  else if(path == "/playback/resume")
    m_client.controlPlayback(Client::Playback::Resume);
  else if(path == "/playback/restart_item")
    m_client.controlPlayback(Client::Playback::RestartItem);
  else if(path == "/playback/previous_item")
    m_client.controlPlayback(Client::Playback::PreviousItem);
  else if(path == "/playback/next_item")
    m_client.controlPlayback(Client::Playback::NextItem);
}

void Device::updateFeedback()
{
  if(m_mailbox)
  {
    std::lock_guard guard{m_mailbox->mutex};
    m_mailbox->ready = m_client.ready();
    m_mailbox->busy = m_client.busy();
    m_mailbox->waitableRead = m_client.canWaitForStatus();
    m_mailbox->fresh = m_client.catalogueFresh();
    m_mailbox->epoch = m_client.sessionEpoch();
    m_mailbox->scene = m_client.preparedScene();
    m_mailbox->playlist = m_client.preparedPlaylist();
  }
  const auto set = [this](const QString& path, const ossia::value& value) {
    if(auto* parameter = m_parameters.value(path))
      parameter->set_value(value);
  };
  set("/connection/ready", m_client.ready());
  set("/connection/busy", m_client.busy());
  set("/connection/phase", m_client.phase().toStdString());
  set("/connection/error", m_client.error().toStdString());
  set("/state/mode", m_client.mode().toStdString());
  set("/state/status", m_client.statusJson().toStdString());
  set("/media/catalogue", m_client.catalogueJson().toStdString());
  set("/media/fresh", m_client.catalogueFresh());
  set("/shows/scene", m_client.preparedScene().toStdString());
  set("/shows/playlist", m_client.preparedPlaylist().toStdString());
  set("/shows/scene_available", m_client.sceneAvailable());
  set("/shows/playlist_available", m_client.playlistAvailable());
  set("/commands/delivery", m_client.delivery().toStdString());
  set("/commands/file", m_client.commandFile().toStdString());
  set("/commands/action", m_client.commandAction().toStdString());
  set("/playback/available", m_client.canControlPlayback());
  set("/playback/playlist_available", m_client.canNavigatePlaylist());
}
}
