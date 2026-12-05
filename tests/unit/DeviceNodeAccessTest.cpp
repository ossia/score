// Why a device node cannot be opened, as the evdev and HID devices say it.

#include <Protocols/DeviceNodeAccess.hpp>

#include <QFile>
#include <QTemporaryFile>

#include <catch2/catch_test_macros.hpp>

#include <unistd.h>

TEST_CASE("A device node that can be opened has no problem", "[unit][device]")
{
  QTemporaryFile f;
  REQUIRE(f.open());
  CHECK(Protocols::deviceNodeAccessProblem(f.fileName()).isEmpty());
  CHECK(Protocols::deviceNodeAccessProblem(f.fileName(), true).isEmpty());
}

TEST_CASE("A device node that is not there says so", "[unit][device]")
{
  const auto why = Protocols::deviceNodeAccessProblem("/dev/input/not-a-device");
  CHECK(why.startsWith("/dev/input/not-a-device: "));
  CHECK(!why.contains("usermod"));
}

TEST_CASE("A denied device node names the group to join", "[unit][device]")
{
  if(::geteuid() == 0)
    SKIP("root opens everything");

  // Our own file without rights: denied, and no group would change that
  QTemporaryFile f;
  REQUIRE(f.open());
  REQUIRE(f.setPermissions({}));
  const auto own = Protocols::deviceNodeAccessProblem(f.fileName());
  CHECK(own.contains("permission denied"));
  CHECK(!own.contains("usermod"));

  // Read only: writing is what is denied
  REQUIRE(f.setPermissions(QFile::ReadOwner));
  CHECK(Protocols::deviceNodeAccessProblem(f.fileName()).isEmpty());
  CHECK(Protocols::deviceNodeAccessProblem(f.fileName(), true).contains("denied"));

  // A node of another user and of a group we are not in, where there is one
  for(const char* path : {"/dev/input/event0", "/dev/hidraw0", "/dev/mem"})
  {
    if(::access(path, F_OK) != 0 || ::access(path, R_OK) == 0)
      continue;
    const auto why = Protocols::deviceNodeAccessProblem(path);
    INFO(why.toStdString());
    CHECK(why.contains("permission denied"));
    if(why.contains("group"))
      CHECK(why.contains("sudo usermod -aG "));
  }
}
