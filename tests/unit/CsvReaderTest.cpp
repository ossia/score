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
#include <cstring>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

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

std::size_t rows_of(const Obj::player_thread& p)
{
  return p.first_is_timestamp ? p.m_vec_ts.size() : p.m_vec_no_ts.size();
}

//! size readable bytes, then a page that cannot be read
struct GuardedBuffer
{
  char* data{};
  std::size_t total{};
  explicit GuardedBuffer(std::size_t size)
  {
#if defined(_WIN32)
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const std::size_t page = info.dwPageSize;
    REQUIRE(size % page == 0);
    total = size + page;
    data = static_cast<char*>(
        VirtualAlloc(nullptr, total, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    REQUIRE(data);
    DWORD old{};
    REQUIRE(VirtualProtect(data + size, page, PAGE_NOACCESS, &old));
#else
    const std::size_t page = sysconf(_SC_PAGESIZE);
    REQUIRE(size % page == 0);
    total = size + page;
    void* p = mmap(
        nullptr, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(p != MAP_FAILED);
    data = static_cast<char*>(p);
    REQUIRE(mprotect(data + size, page, PROT_NONE) == 0);
#endif
  }
  ~GuardedBuffer()
  {
#if defined(_WIN32)
    VirtualFree(data, 0, MEM_RELEASE);
#else
    munmap(data, total);
#endif
  }
  GuardedBuffer(const GuardedBuffer&) = delete;
  GuardedBuffer& operator=(const GuardedBuffer&) = delete;
};

//! The values a player has pushed to the device after one tick
struct Played
{
  float a;
  int b;
  std::string s;
  bool operator==(const Played&) const = default;
  friend std::ostream& operator<<(std::ostream& s, const Played& p)
  {
    return s << '{' << p.a << ", " << p.b << ", \"" << p.s << "\"}";
  }
};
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

// The recorder quotes a string with a newline, and doubles the quotes in it;
// the player reads it back as one value of one row.
TEST_CASE("CSV: a recorded string with a newline plays back", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Device d;
    QTemporaryDir dir;
    const std::string path = dir.filePath("rec.csv").toStdString();
    {
      Obj::recorder_thread r{doc->context()};
      r.filename = path;
      r.roots = d.roots;
      r.setSeparator(Obj::Colon);
      r.setActive(true);
      d.a->push_value(1.5f);
      d.b->push_value(3);
      d.s->push_value(std::string{"line1\nline2"});
      r.write(0);
      d.s->push_value(std::string{"say \"hi\",\nbye"});
      r.write(30'000);
      d.a->push_value(2.5f);
      d.b->push_value(4);
      d.s->push_value(std::string{"x"});
      r.write(60'000);
      r.setActive(false);
    }

    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      d.reset();
      auto p = open_player(
          doc->context(), d, QString::fromStdString(path), timestamped);
      REQUIRE(rows_of(*p) == 3);
      p->read();
      CHECK(ossia::convert<std::string>(d.s->value()) == "line1\nline2");
      CHECK(ossia::convert<float>(d.a->value()) == 1.5f);
      CHECK(ossia::convert<int>(d.b->value()) == 3);

      // Untimed, the timestamp column is read as a column of its own.
      const std::size_t s_column = timestamped ? 2 : 3;
      const auto& row1 = timestamped ? p->m_vec_ts.nth(1)->second : p->m_vec_no_ts[1];
      REQUIRE(row1.size() == s_column + 1);
      CHECK(ossia::convert<std::string>(row1[s_column]) == "say \"hi\",\nbye");
      const auto& row2 = timestamped ? p->m_vec_ts.nth(2)->second : p->m_vec_no_ts[2];
      REQUIRE(row2.size() == s_column + 1);
      CHECK(ossia::convert<std::string>(row2[s_column]) == "x");
    }
  });
}

// A hand-made file with a quote inside an unquoted cell: the quote is part
// of the cell, and the rows after it are read as they are.
TEST_CASE("CSV: a stray quote in a cell does not swallow the next rows", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Device d;
    QTemporaryDir dir;
    auto cells = [](const std::vector<ossia::value>& row) {
      REQUIRE(row.size() == 2);
      return std::pair{ossia::convert<std::string>(row[0]), ossia::convert<int>(row[1])};
    };
    using Row = std::pair<std::string, int>;

    {
      d.reset();
      auto p = open_player(
          doc->context(), d,
          write_file(dir, "/foo/s,/foo/b\nx\"y,2\nz,3\n\"w\",4\n"), false);
      REQUIRE(rows_of(*p) == 3);
      CHECK(cells(p->m_vec_no_ts[0]) == Row{"x\"y", 2});
      CHECK(cells(p->m_vec_no_ts[1]) == Row{"z", 3});
      CHECK(cells(p->m_vec_no_ts[2]) == Row{"w", 4});
      p->read();
      CHECK(ossia::convert<std::string>(d.s->value()) == "x\"y");
      CHECK(ossia::convert<int>(d.b->value()) == 2);
      p->read();
      CHECK(ossia::convert<std::string>(d.s->value()) == "z");
      CHECK(ossia::convert<int>(d.b->value()) == 3);
    }

    {
      d.reset();
      auto p = open_player(
          doc->context(), d,
          write_file(dir, "timestamp,/foo/s,/foo/b\n0,x\"y,2\n30,z,3\n60,w\",4\n"),
          true);
      REQUIRE(rows_of(*p) == 3);
      CHECK(cells(p->m_vec_ts.at(0)) == Row{"x\"y", 2});
      CHECK(cells(p->m_vec_ts.at(30)) == Row{"z", 3});
      CHECK(cells(p->m_vec_ts.at(60)) == Row{"w\"", 4});
    }
  });
}

// "" is an empty cell, as the recorder writes a value it cannot print: the
// next cell is still its own.
TEST_CASE("CSV: an empty quoted cell is empty", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Device d;
    QTemporaryDir dir;
    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      d.reset();
      auto p = open_player(
          doc->context(), d,
          write_file(
              dir, timestamped ? "timestamp,/foo/a,/foo/b,/foo/s\n0,\"\",3,z\n"
                               : "/foo/a,/foo/b,/foo/s\n\"\",3,z\n"),
          timestamped);
      CHECK(rows_of(*p) == 1);
      p->read();
      CHECK(ossia::convert<float>(d.a->value()) == -1.f);
      CHECK(ossia::convert<int>(d.b->value()) == 3);
      CHECK(ossia::convert<std::string>(d.s->value()) == "z");
    }
  });
}

// Windows line ends: every row plays the values of the same file with Unix
// ones, a blank line included.
TEST_CASE("CSV: a file with CRLF line ends plays as with LF", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Device d;
    QTemporaryDir dir;
    auto play_all = [&](std::string_view text) {
      d.reset();
      auto p = open_player(doc->context(), d, write_file(dir, text), false);
      std::vector<Played> out;
      for(std::size_t i = 0; i < p->m_vec_no_ts.size(); i++)
      {
        p->read();
        out.push_back(
            {ossia::convert<float>(d.a->value()), ossia::convert<int>(d.b->value()),
             ossia::convert<std::string>(d.s->value())});
      }
      return out;
    };

    const auto lf = play_all("/foo/a,/foo/b,/foo/s\n1.5,3,x\n\n2.5,4,y\n");
    const auto crlf
        = play_all("/foo/a,/foo/b,/foo/s\r\n1.5,3,x\r\n\r\n2.5,4,y\r\n");
    REQUIRE(!lf.empty());
    CHECK(lf.front() == Played{1.5f, 3, "x"});
    CHECK(lf.back() == Played{2.5f, 4, "y"});
    CHECK(crlf == lf);

    d.reset();
    auto p = open_player(
        doc->context(), d,
        write_file(dir, "timestamp,/foo/a,/foo/b,/foo/s\r\n0,1.5,3,x\r\n"), true);
    CHECK(rows_of(*p) == 1);
    p->read();
    CHECK(ossia::convert<float>(d.a->value()) == 1.5f);
    CHECK(ossia::convert<int>(d.b->value()) == 3);
    CHECK(ossia::convert<std::string>(d.s->value()) == "x");
  });
}

// The last row ends the file with a quoted cell and no newline, the file a
// whole number of pages: the parser must stop at the last byte of the
// mapping. Where the file is mapped, the next page may be readable and hide
// a read past the end; the same bytes are also parsed followed by a page
// that cannot be read.
TEST_CASE("CSV: a quoted last cell at the end of a page-sized file", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Device d;
    QTemporaryDir dir;
    // A multiple of every page size in use (4, 16 and 64 KiB)
    constexpr std::size_t size = 65536;
    std::string text = "timestamp,/foo/s\n0,\"";
    const std::size_t prefix = text.size();
    text.append(size - prefix - 1, 'x');
    text += '"';
    REQUIRE(text.size() == size);
    const std::string expected(size - prefix - 1, 'x');

    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      d.reset();
      auto p = open_player(doc->context(), d, write_file(dir, text), timestamped);
      CHECK(rows_of(*p) == 1);
      p->read();
      CHECK(ossia::convert<std::string>(d.s->value()) == expected);
    }

    GuardedBuffer buf{size};
    std::memcpy(buf.data, text.data(), size);
    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      d.reset();
      Obj::player_thread p{doc->context()};
      p.roots = d.roots;
      p.first_is_timestamp = timestamped;
      p.read<csv2::Reader<>>({buf.data, size});
      CHECK(rows_of(p) == 1);
      p.read();
      CHECK(ossia::convert<std::string>(d.s->value()) == expected);
    }
  });
}
