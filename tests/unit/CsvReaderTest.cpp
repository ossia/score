// The CSV object's reader on files that are easy to misread: each file is
// mapped and parsed by the player as the object does it, and the values it
// plays are checked.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/base/parameter_data.hpp>
#include <ossia/network/common/complex_type.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <AvndProcesses/DeviceRecorder.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>

namespace
{
using Obj = avnd_tools::DeviceRecorder;

struct Device
{
  ossia::net::generic_device dev{
      std::make_unique<ossia::net::multiplex_protocol>(), "dev"};
  ossia::net::parameter_base* a
      = ossia::create_parameter(dev.get_root_node(), "/foo/a", "float");
  ossia::net::parameter_base* b
      = ossia::create_parameter(dev.get_root_node(), "/foo/b", "int");
  ossia::net::parameter_base* s
      = ossia::create_parameter(dev.get_root_node(), "/foo/s", "string");
  std::vector<ossia::net::node_base*> roots{
      &a->get_node(), &b->get_node(), &s->get_node()};

  void reset()
  {
    a->push_value(-1.f);
    b->push_value(-1);
    s->push_value(std::string{"unset"});
  }
};

QString write_file(QTemporaryDir& dir, std::string_view text)
{
  const QString path = dir.filePath("in.csv");
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  REQUIRE(f.write(text.data(), qint64(text.size())) == qint64(text.size()));
  return path;
}

//! The file mapped and parsed, as the object's worker does on activation
std::unique_ptr<Obj::player_thread> open_player(
    const score::DocumentContext& ctx, const Device& d, const QString& path,
    bool timestamped)
{
  auto p = std::make_unique<Obj::player_thread>(ctx);
  p->filename = path.toStdString();
  p->roots = d.roots;
  p->first_is_timestamp = timestamped;
  p->setSeparator(Obj::Colon);
  p->setActive(true);
  return p;
}
}

// With Timestamped on, the header's first cell is skipped: an empty header
// has none, and the reader must not run past the line.
TEST_CASE("CSV: a file of one line, or whose first line is empty", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Device d;
    QTemporaryDir dir;
    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      for(std::string_view text :
          {"timestamp,/foo/a,/foo/b", "\n0,1\n", "\n0,1\n30,2\n", "\n"})
      {
        INFO("file: " << std::string(text));
        d.reset();
        auto p = open_player(doc->context(), d, write_file(dir, text), timestamped);
        CHECK(std::ranges::none_of(p->m_map, [](auto& m) { return m.second; }));
        p->read();
        p->read();
        CHECK(ossia::convert<float>(d.a->value()) == -1.f);
        CHECK(ossia::convert<int>(d.b->value()) == -1);
      }
    }
  });
}
