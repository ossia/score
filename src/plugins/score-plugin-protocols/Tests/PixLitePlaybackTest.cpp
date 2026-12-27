// SPDX-License-Identifier: MIT
#include <Protocols/PixLite/Client.hpp>
#include <Protocols/PixLite/CueMailbox.hpp>

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <catch2/catch_all.hpp>

#include <thread>

TEST_CASE("PixLite holds one cue until the editor releases it", "[pixlite]")
{
  using Mailbox = PixLite::CueMailbox;
  using Kind = Mailbox::Kind;
  Mailbox box;
  REQUIRE(box.publish(7, true, false, true));
  std::string file(63, 'a');
  const auto before = std::chrono::steady_clock::now();
  REQUIRE(box.submit("/shows/cue_scene", Kind::Show, file));
  const auto after = std::chrono::steady_clock::now();
  file.clear();

  // With the editor stalled, a burst must neither wait nor overwrite the cue.
  int accepted{};
  std::thread engine{[&] {
    for(int i = 0; i < 10000; ++i)
      accepted += box.submit("/mode/live", Kind::Output);
  }};
  engine.join();
  CHECK(accepted == 0);
  CHECK(box.takeRejection(7) == Mailbox::Rejection::Busy);
  CHECK(box.takeRejection(7) == Mailbox::Rejection::None);
  const auto* cue = box.take();
  REQUIRE(cue);
  CHECK(cue->epoch == 7);
  CHECK(cue->deadline >= before + std::chrono::milliseconds{250});
  CHECK(cue->deadline <= after + std::chrono::milliseconds{250});
  CHECK(std::string(cue->file.data(), cue->length) == std::string(63, 'a'));
  CHECK_FALSE(box.take());
  CHECK_FALSE(box.publish(7, true, false, true));
  CHECK_FALSE(box.submit("/mode/live", Kind::Output));
  CHECK(box.submit("/connection/disconnect", Kind::Disconnect));
  CHECK_FALSE(box.submit("/connection/disconnect", Kind::Disconnect));
  CHECK(box.takeDisconnect(7));
  CHECK_FALSE(box.takeDisconnect(7));
  box.release();
  CHECK(box.submit("/mode/live", Kind::Output));
}

TEST_CASE("PixLite can cancel a cue before the first editor tick", "[pixlite]")
{
  using Mailbox = PixLite::CueMailbox;
  using Kind = Mailbox::Kind;
  Mailbox box;
  box.publish(1, true, false, true);
  REQUIRE(box.submit("/shows/play_scene", Kind::Show));
  REQUIRE(box.submit("/connection/disconnect", Kind::Disconnect));
  CHECK_FALSE(box.submit("/connection/disconnect", Kind::Disconnect));

  REQUIRE(box.takeDisconnect(1));
  CHECK_FALSE(box.publish(2, false, false, false));
  const auto* stale = box.take();
  REQUIRE(stale);
  CHECK(stale->epoch == 1);
  box.release();
  CHECK(box.publish(3, true, false, true));
  CHECK_FALSE(box.take());
  CHECK_FALSE(box.takeDisconnect(3));
}

TEST_CASE("PixLite admission and notices belong to one session", "[pixlite]")
{
  using Mailbox = PixLite::CueMailbox;
  using Kind = Mailbox::Kind;
  Mailbox box;
  CHECK_FALSE(box.submit("/connection/connect", Kind::Local));
  box.publish(0, false, false, false);
  CHECK_FALSE(box.submit("/mode/live", Kind::Output));
  CHECK(box.takeRejection(0) == Mailbox::Rejection::Offline);
  box.publish(1, true, false, false);
  CHECK_FALSE(box.submit("/shows/play_scene", Kind::Show));
  CHECK(box.takeRejection(1) == Mailbox::Rejection::Stale);
  box.publish(1, true, false, true);
  CHECK_FALSE(box.submit("/shows/cue_scene", Kind::Show, std::string(64, 'b')));
  CHECK(box.takeRejection(1) == Mailbox::Rejection::TooLong);
  REQUIRE(box.submit("/mode/blank", Kind::Output));
  CHECK(box.submit("/connection/disconnect", Kind::Disconnect));
  CHECK_FALSE(box.submit("/mode/live", Kind::Output));
  box.publish(2, true, true, true);
  CHECK_FALSE(box.takeDisconnect(2));
  CHECK(box.takeRejection(2) == Mailbox::Rejection::None);
  REQUIRE(box.take());
  box.release();
  CHECK_FALSE(box.submit("/mode/live", Kind::Output));
  box.retire();
  CHECK_FALSE(box.submit("/connection/connect", Kind::Local));
}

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
