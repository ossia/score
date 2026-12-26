// SPDX-License-Identifier: MIT
#include <Protocols/PixLite/Client.hpp>

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <catch2/catch_all.hpp>

TEST_CASE(
    "PixLite distinguishes playback acknowledgements from malformed replies",
    "[pixlite]")
{
  int argc = 1;
  char name[] = "pixlite";
  char* argv[] = {name, nullptr};
  QCoreApplication app{argc, argv};
  QStringList operations;
  bool paused = false;
  QTcpServer server;
  REQUIRE(server.listen(QHostAddress::LocalHost));
  QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
    auto* socket = server.nextPendingConnection();
    QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
      const auto bytes = socket->peek(socket->bytesAvailable());
      const auto split = bytes.indexOf("\r\n\r\n");
      if(split < 0)
        return;
      QJsonObject reply;
      if(bytes.startsWith("GET /ver "))
      {
        reply = QJsonDocument::fromJson(R"({
          "resp":"version","result":{"prodFamily":1349089331,"prodName":"Test",
          "apiVer":[{"maj":"v1","min":[0,10]}],"operUser":{"en":true,"authReqd":false}}
        })")
                    .object();
      }
      else
      {
        const auto request = QJsonDocument::fromJson(bytes.mid(split + 4)).object();
        if(request.isEmpty())
          return; // The POST body can arrive separately from the headers.
        const auto method = request.value("req").toString();
        reply = {{"resp", method}, {"id", request.value("id")}};
        if(method == "statusRead")
        {
          const QJsonObject state{{"paus", paused}};
          const QJsonObject status{{"mode", "playback"}, {"state", state}};
          reply.insert("result", QJsonObject{{"status", status}});
        }
        else if(method == "fileList")
        {
          const QJsonObject show{{"file", "Evening.pl"}, {"attr", "v"}, {"size", 123}};
          reply.insert("result", QJsonObject{{"files", QJsonArray{show}}});
        }
        else if(method == "playbackCtrl")
        {
          operations.append(request.value("params").toObject().value("op").toString());
          if(operations.size() == 1)
            paused = true; // The normal reply has only resp and id.
          else
            reply.insert("result", false);
        }
      }
      socket->readAll();
      const auto body = QJsonDocument{reply}.toJson(QJsonDocument::Compact);
      socket->write(
          "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
          "Connection: close\r\nContent-Length: "
          + QByteArray::number(body.size()) + "\r\n\r\n" + body);
      socket->disconnectFromHost();
    });
  });

  PixLite::Client client;
  const auto waitForReply = [&] {
    QEventLoop loop;
    QObject::connect(&client, &PixLite::Client::changed, &loop, [&] {
      if(!client.busy())
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    if(client.busy())
      loop.exec();
    REQUIRE_FALSE(client.busy());
  };
  client.connectTo("127.0.0.1", server.serverPort(), {});
  waitForReply();
  REQUIRE(client.ready());
  CHECK(operations.isEmpty());
  const auto catalogue = client.catalogueJson();
  CHECK(
      QJsonDocument::fromJson(catalogue.toUtf8()).object()["playlists"].toArray()
      == QJsonArray{"Evening.pl"});
  const auto initialStatus = client.statusJson();
  client.preparePlaylist("Evening");
  CHECK(client.preparedPlaylist() == "Evening.pl");
  CHECK(client.statusJson() == initialStatus);
  CHECK(operations.isEmpty());
  REQUIRE(client.controlPlayback(PixLite::Client::Playback::Pause));
  waitForReply();
  CHECK(client.delivery() == "Accepted");
  CHECK(client.catalogueJson() == catalogue);
  CHECK(client.statusJson() != initialStatus);
  const auto status = QJsonDocument::fromJson(client.statusJson().toUtf8()).object();
  CHECK(status.value("state").toObject().value("paus").toBool());
  REQUIRE(client.controlPlayback(PixLite::Client::Playback::Resume));
  waitForReply();
  CHECK(client.delivery() == "Unknown");
  CHECK_FALSE(client.ready());
  CHECK_FALSE(client.catalogueFresh());
  CHECK(client.statusJson() == "{}");
  CHECK_FALSE(client.controlPlayback(PixLite::Client::Playback::Resume));
  CHECK(operations == QStringList{"Paus", "Play"});
}
