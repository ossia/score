// SPDX-License-Identifier: MIT
#pragma once
#include "Transport.hpp"

#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

namespace PixLite
{
// One explicitly connected operator session. Constructing the client does no I/O.
class Client final : public QObject
{
  W_OBJECT(Client)

public:
  enum class Mode
  {
    Live,
    Blank,
    Freeze
  };
  enum class Playback
  {
    Pause,
    Resume,
    RestartItem,
    PreviousItem,
    NextItem
  };
  explicit Client(QObject* parent = nullptr);
  ~Client() override;

  void connectTo(QString host, int port, QString password);
  W_SLOT(connectTo)
  void disconnectFrom();
  W_SLOT(disconnectFrom)
  void refreshStatus();
  W_SLOT(refreshStatus)
  void refreshStatistics();
  W_SLOT(refreshStatistics)
  void refreshMedia();
  W_SLOT(refreshMedia)
  void prepareScene(QString name);
  W_SLOT(prepareScene)
  void preparePlaylist(QString name);
  W_SLOT(preparePlaylist)

  // C++ only. Output enters through the native device's guarded routes.
  bool playScene(const QString& name);
  bool playPlaylist(const QString& name);
  bool setMode(Mode mode);
  bool controlPlayback(Playback operation);
  bool rejectCommand(const QString& reason);

  bool ready() const { return m_ready; }
  bool busy() const { return m_busy; }
  QString phase() const { return m_phase; }
  QString error() const { return m_error; }
  QString product() const { return m_product; }
  QString mode() const { return m_status.value("mode").toString(); }
  QString statusJson() const { return m_statusJson; }
  QStringList scenes() const { return m_scenes; }
  QStringList playlists() const { return m_playlists; }
  QString preparedScene() const { return m_preparedScene; }
  QString preparedPlaylist() const { return m_preparedPlaylist; }
  bool catalogueFresh() const { return m_catalogueFresh; }
  bool sceneAvailable() const;
  bool playlistAvailable() const;
  QString catalogueJson() const { return m_catalogueJson; }
  QString delivery() const { return m_delivery; }
  QString commandFile() const { return m_commandFile; }
  QString commandAction() const { return m_commandAction; }
  bool canControlPlayback() const;
  bool canNavigatePlaylist() const;
  bool canWaitForStatus() const;
  quint64 sessionEpoch() const { return m_sessionEpoch; }
  void changed() W_SIGNAL(changed);
  void catalogueChanged() W_SIGNAL(catalogueChanged);
  void selectionChanged() W_SIGNAL(selectionChanged);
  bool statisticsSupported() const { return m_apiMinor == 10; }
  QVariantMap deviceStats() const { return m_deviceStats; }
  W_PROPERTY(bool, statisticsSupported READ statisticsSupported NOTIFY changed)
  W_PROPERTY(QVariantMap, deviceStats READ deviceStats NOTIFY changed)
  W_PROPERTY(bool, ready READ ready NOTIFY changed)
  W_PROPERTY(bool, busy READ busy NOTIFY changed)
  W_PROPERTY(QString, phase READ phase NOTIFY changed)
  W_PROPERTY(QString, error READ error NOTIFY changed)
  W_PROPERTY(QString, product READ product NOTIFY changed)
  W_PROPERTY(QString, mode READ mode NOTIFY changed)
  W_PROPERTY(QString, statusJson READ statusJson NOTIFY changed)
  W_PROPERTY(QStringList, scenes READ scenes NOTIFY catalogueChanged)
  W_PROPERTY(QStringList, playlists READ playlists NOTIFY catalogueChanged)
  W_PROPERTY(QString, preparedScene READ preparedScene NOTIFY selectionChanged)
  W_PROPERTY(QString, preparedPlaylist READ preparedPlaylist NOTIFY selectionChanged)
  W_PROPERTY(bool, catalogueFresh READ catalogueFresh NOTIFY changed)
  W_PROPERTY(bool, sceneAvailable READ sceneAvailable NOTIFY changed)
  W_PROPERTY(bool, playlistAvailable READ playlistAvailable NOTIFY changed)
  W_PROPERTY(QString, delivery READ delivery NOTIFY changed)
  W_PROPERTY(QString, commandFile READ commandFile NOTIFY changed)
  W_PROPERTY(QString, commandAction READ commandAction NOTIFY changed)
  W_PROPERTY(bool, canControlPlayback READ canControlPlayback NOTIFY changed)
  W_PROPERTY(bool, canNavigatePlaylist READ canNavigatePlaylist NOTIFY changed)

private:
  enum class Expected
  {
    File,
    Live,
    Blank,
    Freeze,
    Acknowledgement
  };
  void acceptVersion(const QString& payload);
  void receive(const QString& payload);
  void fail(const QString& reason);
  void clearSession();
  bool acceptStatus(const QJsonValue& value);
  void updateCatalogue(QStringList scenes, QStringList playlists);
  bool acceptCatalogue(const QJsonValue& value);
  QString requestPhase() const;
  void send(QString name, const QByteArray& params);
  bool playFile(const QString& name, bool playlist);
  bool startCommand(
      QString request, const QByteArray& params, Expected expected, QString action,
      QString file = {});
  bool expectedStatus() const;
  static QString
  resolveFile(const QString& input, const QStringList& files, const QString& suffix);

  Transport m_transport;
  QTimer m_statusPollTimer;
  QString m_host;
  int m_port{};
  int m_apiMinor{};
  QVariantMap m_deviceStats;
  QByteArray m_passwordHash;
  bool m_identified{};
  quint32 m_nextId{};
  quint32 m_pendingId{};
  QString m_pendingName;
  bool m_pendingWrite{};
  quint64 m_sessionEpoch{};
  QString m_delivery{QStringLiteral("Idle")};
  QString m_commandFile;
  QString m_commandAction;
  Expected m_expected{Expected::File};
  bool m_initialCatalogue{};
  bool m_catalogueFresh{};
  QStringList m_scenes;
  QStringList m_playlists;
  QString m_preparedScene;
  QString m_preparedPlaylist;
  bool m_ready{};
  bool m_busy{};
  QString m_phase{QStringLiteral("Disconnected")};
  QString m_error;
  QString m_product;
  // Explorer and QML read these snapshots on every busy or delivery change.
  QJsonObject m_status;
  QString m_statusJson{QStringLiteral("{}")};
  QString m_catalogueJson{QStringLiteral("{\"playlists\":[],\"scenes\":[]}")};
};
}
