// The CSV object's reader on files that are easy to misread: each file is
// mapped and parsed by the player as the object's worker does it, and the
// values of the table it gives the execution thread are checked.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <score/tools/ProjectFiles.hpp>

#include <AvndProcesses/DeviceRecorder.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <memory>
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

QString write_file(QTemporaryDir& dir, std::string_view text)
{
  const QString path = dir.filePath("in.csv");
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  REQUIRE(f.write(text.data(), qint64(text.size())) == qint64(text.size()));
  return path;
}

//! The file mapped and parsed, as the object's worker does on activation
std::unique_ptr<Obj::table>
read_table(const score::DocumentContext& ctx, const QString& path, bool timestamped)
{
  Obj::player_thread p{score::pathRoots(ctx)};
  p.filename = path.toStdString();
  p.first_is_timestamp = timestamped;
  p.setSeparator(Obj::Comma);
  auto t = p.reopen(0);
  REQUIRE(t);
  return t;
}

std::size_t rows_of(const Obj::table& t)
{
  return t.timestamped ? t.timed.size() : t.untimed.size();
}

//! The n-th row, in the order the object plays them
const std::vector<ossia::value>& row_of(const Obj::table& t, std::size_t n)
{
  return t.timestamped ? t.timed.nth(n)->second : t.untimed[n];
}

int values_in(const Obj::table& t)
{
  int n = 0;
  auto count = [&](const std::vector<ossia::value>& row) {
    for(auto& v : row)
      n += v.valid();
  };
  for(auto& [_, row] : t.timed)
    count(row);
  for(auto& row : t.untimed)
    count(row);
  return n;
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
}

// A file with no row under its header, or no header: nothing is read past
// the header line, whether the first column is the time or not. With
// Timestamped on, the header's first cell is skipped: an empty header has
// none, and the reader must not run past the line.
TEST_CASE("CSV: a file of one line, or whose first line is empty", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QTemporaryDir dir;
    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);

      // The header and its newline
      {
        auto t = read_table(
            doc->context(), write_file(dir, "timestamp,/a,/b\n"), timestamped);
        CHECK(
            t->columns
            == (timestamped ? std::vector<std::string>{"/a", "/b"}
                            : std::vector<std::string>{"timestamp", "/a", "/b"}));
        CHECK(t->timed.empty());
        CHECK(t->untimed.empty());
      }

      // Only the time column
      {
        auto t
            = read_table(doc->context(), write_file(dir, "timestamp\n0\n"), timestamped);
        if(timestamped)
        {
          CHECK(t->columns.empty());
          CHECK(values_in(*t) == 0);
        }
        else
        {
          CHECK(t->columns == std::vector<std::string>{"timestamp"});
          REQUIRE(t->untimed.size() == 1);
          CHECK(ossia::convert<int>(t->untimed[0][0]) == 0);
        }
      }

      // One line without its newline: the header line is no row of values
      {
        auto t = read_table(
            doc->context(), write_file(dir, "timestamp,/foo/a,/foo/b"), timestamped);
        CHECK(t->timed.empty());
        CHECK(values_in(*t) == 0);
      }

      // The first line is empty: there is no column to give a value to
      for(std::string_view text : {"\n0,1\n", "\n0,1\n30,2\n", "\n"})
      {
        INFO("file: " << std::string(text));
        auto t = read_table(doc->context(), write_file(dir, text), timestamped);
        CHECK(t->columns.empty());
        CHECK(values_in(*t) == 0);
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
    QTemporaryDir dir;
    const QString path = dir.filePath("rec.csv");
    {
      Obj::recorder_thread r{score::pathRoots(doc->context())};
      r.filename = path.toStdString();
      r.columns = {"/foo/a", "/foo/b", "/foo/s"};
      r.setSeparator(Obj::Comma);
      r.setActive(true);
      r.write(0, {1.5f, 3, std::string{"line1\nline2"}});
      r.write(30'000'000, {1.5f, 3, std::string{"say \"hi\",\nbye"}});
      r.write(60'000'000, {2.5f, 4, std::string{"x"}});
      r.setActive(false);
    }

    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      auto t = read_table(doc->context(), path, timestamped);
      REQUIRE(rows_of(*t) == 3);

      // Untimed, the timestamp column is read as a column of its own.
      const std::size_t first = timestamped ? 0 : 1;
      const auto& row0 = row_of(*t, 0);
      REQUIRE(row0.size() == first + 3);
      CHECK(ossia::convert<float>(row0[first]) == 1.5f);
      CHECK(ossia::convert<int>(row0[first + 1]) == 3);
      CHECK(ossia::convert<std::string>(row0[first + 2]) == "line1\nline2");

      const auto& row1 = row_of(*t, 1);
      REQUIRE(row1.size() == first + 3);
      CHECK(ossia::convert<std::string>(row1[first + 2]) == "say \"hi\",\nbye");

      const auto& row2 = row_of(*t, 2);
      REQUIRE(row2.size() == first + 3);
      CHECK(ossia::convert<float>(row2[first]) == 2.5f);
      CHECK(ossia::convert<std::string>(row2[first + 2]) == "x");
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
    QTemporaryDir dir;
    using Row = std::pair<std::string, int>;
    auto cells = [](const std::vector<ossia::value>& row) {
      REQUIRE(row.size() == 2);
      return Row{ossia::convert<std::string>(row[0]), ossia::convert<int>(row[1])};
    };

    {
      auto t = read_table(
          doc->context(), write_file(dir, "/foo/s,/foo/b\nx\"y,2\nz,3\n\"w\",4\n"),
          false);
      REQUIRE(rows_of(*t) == 3);
      CHECK(cells(t->untimed[0]) == Row{"x\"y", 2});
      CHECK(cells(t->untimed[1]) == Row{"z", 3});
      CHECK(cells(t->untimed[2]) == Row{"w", 4});
    }

    {
      auto t = read_table(
          doc->context(),
          write_file(dir, "timestamp,/foo/s,/foo/b\n0,x\"y,2\n30,z,3\n60,w\",4\n"),
          true);
      REQUIRE(rows_of(*t) == 3);
      CHECK(cells(t->timed.at(0)) == Row{"x\"y", 2});
      CHECK(cells(t->timed.at(30)) == Row{"z", 3});
      CHECK(cells(t->timed.at(60)) == Row{"w\"", 4});
    }
  });
}

// "" is an empty cell, as the recorder writes a value it cannot print: the
// next cell is still its own, and nothing is played for the empty one.
TEST_CASE("CSV: an empty quoted cell is empty", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QTemporaryDir dir;
    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      auto t = read_table(
          doc->context(),
          write_file(
              dir, timestamped ? "timestamp,/foo/a,/foo/b,/foo/s\n0,\"\",3,z\n"
                               : "/foo/a,/foo/b,/foo/s\n\"\",3,z\n"),
          timestamped);
      REQUIRE(rows_of(*t) == 1);
      const auto& row = row_of(*t, 0);
      REQUIRE(row.size() == 3);
      CHECK(!row[0].valid());
      CHECK(ossia::convert<int>(row[1]) == 3);
      CHECK(ossia::convert<std::string>(row[2]) == "z");
    }
  });
}

// Windows line ends: every row has the values of the same file with Unix
// ones, a blank line included.
TEST_CASE("CSV: a file with CRLF line ends plays as with LF", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QTemporaryDir dir;
    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      const auto lf = read_table(
          doc->context(),
          write_file(
              dir, timestamped ? "timestamp,/foo/a,/foo/b,/foo/s\n0,1.5,3,x\n\n30,2.5,4,y\n"
                               : "/foo/a,/foo/b,/foo/s\n1.5,3,x\n\n2.5,4,y\n"),
          timestamped);
      const auto crlf = read_table(
          doc->context(),
          write_file(
              dir, timestamped
                       ? "timestamp,/foo/a,/foo/b,/foo/s\r\n0,1.5,3,x\r\n\r\n30,2.5,4,y\r\n"
                       : "/foo/a,/foo/b,/foo/s\r\n1.5,3,x\r\n\r\n2.5,4,y\r\n"),
          timestamped);

      CHECK(lf->columns == std::vector<std::string>{"/foo/a", "/foo/b", "/foo/s"});
      CHECK(crlf->columns == lf->columns);
      REQUIRE(rows_of(*lf) == 2);
      REQUIRE(rows_of(*crlf) == 2);
      for(std::size_t r = 0; r < 2; r++)
      {
        CAPTURE(r);
        const auto& a = row_of(*lf, r);
        const auto& b = row_of(*crlf, r);
        REQUIRE(a.size() == 3);
        REQUIRE(b.size() == 3);
        CHECK(ossia::convert<float>(a[0]) == (r == 0 ? 1.5f : 2.5f));
        CHECK(ossia::convert<int>(a[1]) == (r == 0 ? 3 : 4));
        CHECK(ossia::convert<std::string>(a[2]) == (r == 0 ? "x" : "y"));
        CHECK(a == b);
      }
      if(timestamped)
      {
        CHECK(lf->timed.nth(1)->first == 30);
        CHECK(crlf->timed.nth(1)->first == 30);
      }
    }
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
    QTemporaryDir dir;
    // A multiple of every page size in use (4, 16 and 64 KiB)
    constexpr std::size_t size = 65536;
    std::string text = "timestamp,/foo/s\n0,\"";
    const std::size_t prefix = text.size();
    text.append(size - prefix - 1, 'x');
    text += '"';
    REQUIRE(text.size() == size);
    const std::string expected(size - prefix - 1, 'x');

    auto check = [&](const Obj::table& t, bool timestamped) {
      REQUIRE(rows_of(t) == 1);
      const auto& row = row_of(t, 0);
      const std::size_t col = timestamped ? 0 : 1;
      REQUIRE(row.size() == col + 1);
      CHECK(ossia::convert<std::string>(row[col]) == expected);
    };

    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      auto t = read_table(doc->context(), write_file(dir, text), timestamped);
      check(*t, timestamped);
    }

    GuardedBuffer buf{size};
    std::memcpy(buf.data, text.data(), size);
    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      Obj::player_thread p{score::pathRoots(doc->context())};
      p.first_is_timestamp = timestamped;
      Obj::table t;
      t.timestamped = timestamped;
      p.read<csv2::Reader<>>({buf.data, size}, t);
      check(t, timestamped);
    }
  });
}
