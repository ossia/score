// SPDX-License-Identifier: MIT
#include "Client.hpp"

#include "DiscoveryProtocol.hpp"

#include <ossia/detail/hash_map.hpp>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>
#include <wobjectimpl.h>

W_OBJECT_IMPL(PixLite::Client)

namespace PixLite
{
namespace
{
// A controller may return only some sensors. Keep missing readings absent
// so the panel can distinguish an unavailable value from a measured zero.
QVariantMap parseDeviceStatistics(const QJsonObject& response)
{
  if(response.contains("err"))
    return {};

  const auto statistics
      = response.value("result").toObject().value("statistic").toObject();
  const auto device = statistics.value("dev").toObject();
  const auto temperature = device.value("temp").toObject();
  QVariantMap readings;
  for(const auto* key : {"current", "min", "max"})
  {
    const auto sample = temperature.value(key);
    if(sample.isDouble())
      readings.insert(key, sample.toDouble());
  }
  const auto utilisation = device.value("cpu");
  if(utilisation.isDouble() && utilisation.toDouble() >= 0
     && utilisation.toDouble() <= 100)
    readings.insert("cpu", utilisation.toDouble());
  return readings;
}

bool isApiInteger(const QJsonValue& value, double low, double high)
{
  return value.isDouble() && value.toDouble() >= low && value.toDouble() <= high
         && std::floor(value.toDouble()) == value.toDouble();
}

bool isRootFilename(const QString& name)
{
  if(name.isEmpty() || name.size() > 63)
    return false;
  for(const auto character : name)
    if(character.unicode() < 32 || character.unicode() > 126 || character == '/'
       || character == '\\' || character == '"')
      return false;
  return true;
}

QString commandError(quint32 code)
{
  switch(code)
  {
    case 7:
      return QStringLiteral("Controller busy");
    case 10:
      return QStringLiteral(
          "Command not permitted. Check operator permissions and the current mode");
    case 14:
      return QStringLiteral("No microSD card is available");
    case 15:
      return QStringLiteral("The requested file is not allowed");
    case 16:
      return QStringLiteral("The requested show file was not found");
    case 17:
      return QStringLiteral("The controller could not read the show file");
    case 19:
      return QStringLiteral("The command is currently unavailable");
    default:
      return QStringLiteral("Command rejected");
  }
}
}

Client::Client(QObject* parent)
    : QObject{parent}
    , m_transport{this}
    , m_statusPollTimer{this}
{
  m_statusPollTimer.setInterval(2000);
  connect(&m_transport, &Transport::versionReady, this, &Client::acceptVersion);
  connect(&m_transport, &Transport::responseReady, this, &Client::receive);
  connect(&m_transport, &Transport::failed, this, &Client::fail);
  connect(&m_statusPollTimer, &QTimer::timeout, this, [this] {
    if(m_ready)
      refreshStatus();
  });
}

Client::~Client()
{
  clearSession();
}

void Client::clearSession()
{
  ++m_sessionEpoch;
  if(m_pendingWrite)
    m_delivery = QStringLiteral("Unknown");
  m_pendingWrite = false;
  m_transport.cancel();
  m_statusPollTimer.stop();
  m_passwordHash.fill('\0');
  m_passwordHash.clear();
  m_pendingId = 0;
  m_pendingName.clear();
  m_initialCatalogue = false;
  m_catalogueFresh = false;
  m_identified = false;
  m_ready = false;
  m_busy = false;
  m_status = {};
  m_statusJson = QStringLiteral("{}");
  m_deviceStats.clear();
  m_apiMinor = 0;
}

void Client::disconnectFrom()
{
  const bool writing = m_pendingWrite;
  clearSession();
  m_phase = QStringLiteral("Disconnected");
  m_error = writing ? QStringLiteral(
                          "Delivery unknown. Check the controller before sending "
                          "another command.")
                    : QString{};
  changed();
}

void Client::fail(const QString& reason)
{
  const bool writing = m_pendingWrite;
  clearSession();
  m_phase = QStringLiteral("Disconnected");
  m_error = writing ? QStringLiteral(
                          "Delivery unknown. %1 Check the controller before sending "
                          "another command.")
                          .arg(reason)
                    : reason;
  changed();
}

// Start disarmed. Identify the controller, read status, then fetch its catalogue.
// A new session invalidates every outstanding cue, even at the same address.
void Client::connectTo(QString host, int port, QString password)
{
  clearSession();
  m_host = std::move(host);
  m_port = port;
  m_product.clear();
  m_error.clear();
  updateCatalogue({}, {});
  if(!password.isEmpty())
    m_passwordHash
        = QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha256)
              .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
  password.fill(QChar{});
  password.clear();
  // Observers may replace the session while keeping this QObject alive.
  const QPointer<Client> alive{this};
  const auto epoch = m_sessionEpoch;
  catalogueChanged();
  if(!alive || m_sessionEpoch != epoch)
    return;
  m_initialCatalogue = true;
  m_phase = QStringLiteral("Identifying controller");
  m_busy = true;
  changed();
  if(!alive || m_sessionEpoch != epoch)
    return;
  m_transport.probe(m_host, m_port);
}

void Client::acceptVersion(const QString& payload)
{
  QJsonParseError parseError;
  const auto document = QJsonDocument::fromJson(payload.toUtf8(), &parseError);
  const auto object = document.object();
  const auto result = object.value("result").toObject();
  const auto operatorUser = result.value("operUser").toObject();
  m_apiMinor = supportedApiMinor(result.value("apiVer").toArray());
  if(parseError.error != QJsonParseError::NoError || !document.isObject()
     || object.value("resp") != "version" || object.contains("err")
     || !isApiInteger(result.value("prodFamily"), pixLiteMk3Family, pixLiteMk3Family)
     || !m_apiMinor || !operatorUser.value("en").isBool()
     || !operatorUser.value("en").toBool() || !operatorUser.value("authReqd").isBool()
     || !result.value("prodName").isString()
     || result.value("prodName").toString().isEmpty()
     || result.value("prodName").toString().size() > 63)
  {
    fail(QStringLiteral(
        "Expected a PixLite Mk3 supporting API v1.9 or v1.10 with its operator user "
        "enabled."));
    return;
  }
  if(operatorUser.value("authReqd").toBool() && m_passwordHash.isEmpty())
  {
    fail(QStringLiteral(
        "This controller requires an operator password. Right-click the device "
        "and choose Connect to SHOWTime, or use the optional SHOWTime panel."));
    return;
  }

  m_product = result.value("prodName").toString();
  if(!operatorUser.value("authReqd").toBool())
  {
    m_passwordHash.fill('\0');
    m_passwordHash.clear();
  }
  m_identified = true;
  m_busy = false;
  refreshStatus();
}

void Client::refreshStatus()
{
  if(m_busy || !m_identified)
    return;
  send(QStringLiteral("statusRead"), "{\"path\":[\"\"]}");
}

void Client::refreshStatistics()
{
  if(m_ready && !m_busy && statisticsSupported())
    send(QStringLiteral("statisticRead"), R"({"path":["dev.temp","dev.cpu"]})");
}

void Client::refreshMedia()
{
  if(m_busy || !m_identified)
    return;
  m_catalogueFresh = false;
  m_error.clear();
  send(QStringLiteral("fileList"), "{\"pattern\":[\"*.scn\",\"*.pl\"]}");
}

bool Client::rejectCommand(const QString& reason)
{
  m_error = reason;
  changed();
  return false;
}

bool Client::playScene(const QString& name)
{
  return playFile(name, false);
}

bool Client::playPlaylist(const QString& name)
{
  return playFile(name, true);
}

bool Client::playFile(const QString& name, bool playlist)
{
  if(!m_ready || m_busy)
    return rejectCommand(QStringLiteral(
        "Show not sent. Connect and wait until the current request finishes."));
  const auto file = resolveFile(
      name, playlist ? m_playlists : m_scenes,
      playlist ? QStringLiteral(".pl") : QStringLiteral(".scn"));
  if(!m_catalogueFresh || file.isEmpty())
    return rejectCommand(QStringLiteral(
        "Show not sent. Refresh shows and choose an exact visible filename or name."));

  // The vendor requires ordered keys and ASCII strings without escapes.
  // resolveFile only returns validated root filenames from the fresh catalogue.
  const QByteArray params
      = "{\"op\":\"File\",\"file\":\"" + file.toLatin1() + "\",\"cnt\":0,\"fadeMs\":0}";
  return startCommand(
      QStringLiteral("modePlayback"), params, Expected::File,
      playlist ? QStringLiteral("Play playlist") : QStringLiteral("Play scene"), file);
}

bool Client::setMode(Mode mode)
{
  switch(mode)
  {
    case Mode::Live:
      return startCommand(
          QStringLiteral("modeLive"), "{\"fadeMs\":0}", Expected::Live,
          QStringLiteral("Live"));
    case Mode::Blank:
      return startCommand(
          QStringLiteral("modePlayback"), "{\"op\":\"Blank\",\"durMs\":0,\"fadeMs\":0}",
          Expected::Blank, QStringLiteral("Blank"));
    case Mode::Freeze:
      return startCommand(
          QStringLiteral("modePlayback"), "{\"op\":\"Freeze\",\"durMs\":0,\"fadeMs\":0}",
          Expected::Freeze, QStringLiteral("Freeze"));
  }
  return rejectCommand(QStringLiteral("Unknown mode command. Nothing was sent."));
}

bool Client::canControlPlayback() const
{
  return m_ready && m_status.value("mode") == "playback";
}

bool Client::canWaitForStatus() const
{
  return m_ready && m_busy && !m_pendingWrite && m_pendingName == "statusRead";
}

bool Client::canNavigatePlaylist() const
{
  const auto params = m_status.value("params").toObject();
  const auto file = params.value("file").toString();
  return canControlPlayback() && params.value("op") == "File" && isRootFilename(file)
         && file.endsWith(".pl", Qt::CaseInsensitive);
}

bool Client::controlPlayback(Playback operation)
{
  QByteArray op;
  QString action;
  bool playlist = false;
  // playbackCtrl uses the API spellings below, including "Paus" and "Prv".
  switch(operation)
  {
    case Playback::Pause:
      op = "Paus";
      action = QStringLiteral("Pause");
      break;
    case Playback::Resume:
      op = "Play";
      action = QStringLiteral("Resume");
      break;
    case Playback::RestartItem:
      op = "Rst";
      action = QStringLiteral("Restart item");
      playlist = true;
      break;
    case Playback::PreviousItem:
      op = "Prv";
      action = QStringLiteral("Previous item");
      playlist = true;
      break;
    case Playback::NextItem:
      op = "Nxt";
      action = QStringLiteral("Next item");
      playlist = true;
      break;
    default:
      return rejectCommand(
          QStringLiteral("Unknown playback control. Nothing was sent."));
  }
  if(!m_ready || m_busy)
    return rejectCommand(QStringLiteral(
        "Control not sent. Connect and wait until the current request finishes."));
  if(playlist ? !canNavigatePlaylist() : !canControlPlayback())
    return rejectCommand(
        playlist ? QStringLiteral(
                       "Control not sent. The controller is not playing a playlist.")
                 : QStringLiteral(
                       "Control not sent. The controller is not in playback mode."));
  return startCommand(
      QStringLiteral("playbackCtrl"), "{\"op\":\"" + op + "\",\"fadeMs\":0}",
      Expected::Acknowledgement, std::move(action));
}

bool Client::startCommand(
    QString request, const QByteArray& params, Expected expected, QString action,
    QString file)
{
  if(!m_ready || m_busy)
    return rejectCommand(QStringLiteral(
        "Command not sent. Connect and wait until the current request finishes."));
  m_pendingWrite = true;
  m_expected = expected;
  m_delivery = QStringLiteral("Sending");
  m_commandFile = std::move(file);
  m_commandAction = std::move(action);
  m_error.clear();
  send(std::move(request), params);
  return true;
}

bool Client::expectedStatus() const
{
  if(m_expected == Expected::Live)
    return m_status.value("mode") == "live";
  if(m_status.value("mode") != "playback")
    return false;
  const auto params = m_status.value("params").toObject();
  if(m_expected == Expected::File)
    return params.value("op") == "File" && params.value("file") == m_commandFile;
  return params.value("op") == (m_expected == Expected::Blank ? "Blank" : "Freeze");
}

QString Client::requestPhase() const
{
  if(!m_pendingWrite)
  {
    if(m_pendingName == "statisticRead")
      return QStringLiteral("Reading statistics");
    if(m_pendingName == "fileList")
      return QStringLiteral("Reading media");
    return QStringLiteral("Reading status");
  }
  if(m_expected != Expected::File)
    return QStringLiteral("Sending command");
  return m_commandFile.endsWith(".pl", Qt::CaseInsensitive)
             ? QStringLiteral("Sending playlist")
             : QStringLiteral("Sending scene");
}

void Client::send(QString name, const QByteArray& params)
{
  m_busy = true;
  m_pendingName = std::move(name);
  m_phase = requestPhase();
  if(++m_nextId == 0)
    ++m_nextId;
  m_pendingId = m_nextId;
  const QByteArray message = "{\"req\":\"" + m_pendingName.toLatin1()
                             + "\",\"id\":" + QByteArray::number(m_pendingId)
                             + ",\"params\":" + params + '}';
  const QPointer<Client> alive{this};
  const auto epoch = m_sessionEpoch;
  const auto id = m_pendingId;
  changed();
  if(!alive || m_sessionEpoch != epoch || m_pendingId != id)
    return;
  m_transport.post(m_host, m_port, m_passwordHash, message, m_apiMinor);
}

bool Client::acceptCatalogue(const QJsonValue& value)
{
  if(!value.isArray() || value.toArray().size() > 4096)
    return false;
  QStringList scenes, playlists;
  ossia::hash_set<QString> seen;
  for(const auto& entry : value.toArray())
  {
    const auto object = entry.toObject();
    const auto file = object.value("file").toString();
    if(!entry.isObject() || !object.value("file").isString() || !isRootFilename(file)
       || seen.contains(file)
       || !isApiInteger(object.value("size"), 0, 9007199254740991.))
      return false;
    seen.insert(file);
    const bool scene = file.endsWith(".scn", Qt::CaseInsensitive);
    const bool playlist = file.endsWith(".pl", Qt::CaseInsensitive);
    if(!scene && !playlist)
      continue;
    const auto attribute = object.value("attr").toString();
    if(!object.value("attr").isString() || attribute.isEmpty())
      return false;
    // Later minor versions may introduce visibility values. Keep those files
    // unavailable without invalidating known entries or the connected session.
    if(attribute.front() != 'v')
      continue;
    (scene ? scenes : playlists).append(file);
  }
  scenes.sort(Qt::CaseSensitive);
  playlists.sort(Qt::CaseSensitive);
  updateCatalogue(std::move(scenes), std::move(playlists));
  m_catalogueFresh = true;
  catalogueChanged();
  return true;
}

QString Client::resolveFile(
    const QString& input, const QStringList& files, const QString& suffix)
{
  if(!isRootFilename(input))
    return {};
  if(files.contains(input))
    return input;
  QString found;
  for(const auto& file : files)
    if(file.endsWith(suffix, Qt::CaseInsensitive)
       && file.left(file.size() - suffix.size()) == input)
    {
      if(!found.isEmpty())
        return {};
      found = file;
    }
  return found;
}

void Client::prepareScene(QString name)
{
  if(m_catalogueFresh)
    if(const auto resolved = resolveFile(name, m_scenes, QStringLiteral(".scn"));
       !resolved.isEmpty())
      name = resolved;
  if(m_preparedScene == name)
    return;
  m_preparedScene = std::move(name);
  const QPointer<Client> alive{this};
  selectionChanged();
  if(alive)
    changed();
}

void Client::preparePlaylist(QString name)
{
  if(m_catalogueFresh)
    if(const auto resolved = resolveFile(name, m_playlists, QStringLiteral(".pl"));
       !resolved.isEmpty())
      name = resolved;
  if(m_preparedPlaylist == name)
    return;
  m_preparedPlaylist = std::move(name);
  const QPointer<Client> alive{this};
  selectionChanged();
  if(alive)
    changed();
}

bool Client::sceneAvailable() const
{
  return m_catalogueFresh
         && !resolveFile(m_preparedScene, m_scenes, QStringLiteral(".scn")).isEmpty();
}

bool Client::playlistAvailable() const
{
  return m_catalogueFresh
         && !resolveFile(m_preparedPlaylist, m_playlists, QStringLiteral(".pl"))
                 .isEmpty();
}

void Client::updateCatalogue(QStringList scenes, QStringList playlists)
{
  if(m_scenes == scenes && m_playlists == playlists)
    return;
  m_scenes = std::move(scenes);
  m_playlists = std::move(playlists);
  m_catalogueJson = QString::fromUtf8(
      QJsonDocument{QJsonObject{
                        {"scenes", QJsonArray::fromStringList(m_scenes)},
                        {"playlists", QJsonArray::fromStringList(m_playlists)}}}
          .toJson(QJsonDocument::Compact));
}

bool Client::acceptStatus(const QJsonValue& value)
{
  const auto status = value.toObject();
  if(!value.isObject() || !status.value("mode").isString()
     || status.value("mode").toString().isEmpty()
     || status.value("mode").toString().size() > 64
     || (status.contains("params") && !status.value("params").isObject())
     || (status.contains("state") && !status.value("state").isObject()))
    return false;
  const auto state = status.value("state").toObject();
  if(state.contains("paus") && !state.value("paus").isBool())
    return false;
  if(m_status != status)
  {
    m_status = status;
    m_statusJson
        = QString::fromUtf8(QJsonDocument{status}.toJson(QJsonDocument::Compact));
  }
  return true;
}

void Client::receive(const QString& payload)
{
  QJsonParseError parseError;
  const auto document = QJsonDocument::fromJson(payload.toUtf8(), &parseError);
  if(parseError.error != QJsonParseError::NoError || !document.isObject())
  {
    fail(QStringLiteral("Invalid JSON response."));
    return;
  }
  const auto object = document.object();
  if(!m_pendingId || object.contains("notify") || object.value("resp") != m_pendingName
     || !isApiInteger(object.value("id"), m_pendingId, m_pendingId))
  {
    fail(QStringLiteral("Response does not match the pending request."));
    return;
  }
  if(m_pendingName == "statisticRead")
  {
    // Diagnostics are optional. A rejected read must not disarm playback or
    // leave old readings on screen as if the refresh had succeeded.
    m_deviceStats = parseDeviceStatistics(object);
    m_pendingId = 0;
    m_pendingName.clear();
    m_busy = false;
    m_phase = QStringLiteral("Ready");
    changed();
    return;
  }
  const bool media = m_pendingName == "fileList";
  if((m_pendingWrite || media) && object.contains("err") && !object.contains("result"))
  {
    const auto error = object.value("err").toObject();
    if(isApiInteger(error.value("code"), 1, 4294967295.)
       && error.value("msg").isString())
    {
      const auto code = static_cast<quint32>(error.value("code").toDouble());
      if(m_pendingWrite)
      {
        m_delivery = QStringLiteral("Rejected");
        m_error = commandError(code)
                  + QStringLiteral(" (API code %1). No retry was sent.").arg(code);
        if(code == 14 || code == 16)
          m_catalogueFresh = false;
      }
      else
      {
        m_error = code == 14
                      ? QStringLiteral("No microSD card is available.")
                      : QStringLiteral(
                            "Media request rejected (API code %1). Check storage, "
                            "recording and operator permissions.")
                            .arg(code);
      }
      m_pendingWrite = false;
      m_pendingId = 0;
      m_pendingName.clear();
      m_busy = false;
      m_phase = QStringLiteral("Ready");
      changed();
      return;
    }
  }
  const auto resultValue = object.value("result");
  const auto result = resultValue.toObject();
  // playbackCtrl needs only a matching acknowledgement. Accept extensions
  // only as a result object. The following statusRead establishes actual state.
  const bool acknowledgement = m_pendingWrite && m_expected == Expected::Acknowledgement;
  // Publishing a catalogue may synchronously cancel or replace this request.
  const QPointer<Client> alive{this};
  const auto epoch = m_sessionEpoch;
  const auto id = m_pendingId;
  const bool valid = !object.contains("err")
                     && (resultValue.isUndefined() || resultValue.isObject())
                     && (acknowledgement
                         || (media ? acceptCatalogue(result.value("files"))
                                   : acceptStatus(result.value("status"))));
  if(!alive || m_sessionEpoch != epoch || m_pendingId != id)
    return;
  if(!valid || (m_pendingWrite && !acknowledgement && !expectedStatus()))
  {
    fail(QStringLiteral(
        "Controller rejected the request or returned invalid status or media."));
    return;
  }
  const bool wrote = m_pendingWrite;
  if(wrote)
  {
    m_delivery = QStringLiteral("Accepted");
    // A later local rejection (for example a cue received while busy) must not
    // disappear when this earlier, already-sent command is acknowledged.
  }
  m_pendingWrite = false;
  m_pendingId = 0;
  m_pendingName.clear();
  m_busy = false;
  m_ready = true;
  m_phase = QStringLiteral("Ready");
  if(!m_statusPollTimer.isActive())
    m_statusPollTimer.start();
  if(wrote)
  {
    // A failed follow-up read invalidates state, not this correlated acceptance.
    refreshStatus();
    return;
  }
  if(!media && m_initialCatalogue)
  {
    m_initialCatalogue = false;
    refreshMedia();
    return;
  }
  changed();
}
}
