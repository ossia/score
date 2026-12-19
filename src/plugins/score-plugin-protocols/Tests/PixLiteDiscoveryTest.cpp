// SPDX-License-Identifier: MIT
#include <Protocols/PixLite/DiscoveryProtocol.hpp>

#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_all.hpp>

TEST_CASE("PixLite selects the highest mutually supported API minor", "[pixlite]")
{
  const auto version = [](int minimum, int maximum) {
    return QJsonObject{{"maj", "v1"}, {"min", QJsonArray{minimum, maximum}}};
  };
  CHECK(PixLite::supportedApiMinor({version(0, 9)}) == 9);
  CHECK(PixLite::supportedApiMinor({version(10, 10), version(9, 9)}) == 10);
  CHECK(PixLite::supportedApiMinor({version(9, 11)}) == 10);
  CHECK(PixLite::supportedApiMinor({version(0, 8), version(11, 12)}) == 0);
  CHECK(PixLite::supportedApiMinor({version(10, 9)}) == 0);
}

TEST_CASE(
    "PixLite discovery excludes known devices without skipping an address", "[pixlite]")
{
  QSet<quint64> known;
  for(quint64 mac = 1; mac <= 51; ++mac)
    known.insert(mac);

  const auto packets = PixLite::discoveryRequests(known);
  REQUIRE(packets.size() == 2);
  // First and last MAC occupy six bytes each, followed by the exclusion count.
  CHECK(packets[0].mid(20, 14).toHex() == "0000000000000000000000320032");
  CHECK(packets[1].mid(20).toHex() == "000000000033ffffffffffff0001000000000033");
}

TEST_CASE("PixLite discovery requires an exact 12-digit device MAC", "[pixlite]")
{
  const auto header = QByteArray::fromHex("4469736350726f7421020101");
  const QByteArray fields
      = R"json({"prodFamily":1349089331,"ipAddr":"192.0.2.1",)json"
        R"json("prodName":"Test","hasWebIf":false,"inEmergRecovery":true,)json";
  const auto valid = PixLite::discoveryResponse(
      header + fields + R"json("macAddr":"020000000001"})json");
  REQUIRE(valid.has_value());
  CHECK_FALSE(valid->connectable());
  CHECK_FALSE(
      PixLite::discoveryResponse(
          header + fields + R"json("macAddr":"020000000001\n"})json")
          .has_value());
}

TEST_CASE("PixLite accepts normal firmware replies without a recovery flag", "[pixlite]")
{
  const auto header = QByteArray::fromHex("4469736350726f7421020101");
  QJsonObject fields{
      {"prodFamily", 0x50697833},
      {"macAddr", "020000000084"},
      {"ipAddr", "192.0.2.84"},
      {"prodName", "PixLite A4-S Mk3"},
      {"nickname", "Stage right"},
      {"hasWebIf", true},
      {"authReqd", false},
      {"fwVer", "4.0.0"},
      {"apiVer", QJsonArray{QJsonObject{{"maj", "v1"}, {"min", QJsonArray{0, 10}}}}}};
  const auto parse = [&] {
    return PixLite::discoveryResponse(
        header + QJsonDocument{fields}.toJson(QJsonDocument::Compact));
  };

  const auto device = parse();
  REQUIRE(device.has_value());
  CHECK(device->connectable());
  CHECK(device->apiMinor == 10);

  SECTION("normal metadata is still required")
  {
    fields.remove("fwVer");
    CHECK_FALSE(parse().has_value());
    fields["fwVer"] = "4.0.0";
    fields.remove("apiVer");
    CHECK_FALSE(parse().has_value());
  }
  SECTION("a malformed flag is not equivalent to an omitted flag")
  {
    fields["inEmergRecovery"] = QJsonValue::Null;
    CHECK_FALSE(parse().has_value());
    fields["inEmergRecovery"] = "false";
    CHECK_FALSE(parse().has_value());
  }
  SECTION("recovery mode cannot be selected")
  {
    fields["inEmergRecovery"] = true;
    const auto recovery = parse();
    REQUIRE(recovery.has_value());
    CHECK_FALSE(recovery->connectable());
  }
}
