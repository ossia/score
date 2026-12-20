// With the MSVC ABI, an exported class defines all its members in its DLL,
// including the implicit ones and those of the class templates it derives
// from: each of these classes must not declare a member it cannot define.
// Checked here on every platform, where nothing else instantiates them.

#include <Process/PresetTree.hpp>

#include <catch2/catch_test_macros.hpp>

#include <type_traits>

TEST_CASE("Exported classes that own move-only state cannot be copied", "[dll]")
{
  // Node holds its children by unique_ptr
  CHECK_FALSE(std::is_copy_constructible_v<Process::PresetTree>);
  CHECK_FALSE(std::is_copy_assignable_v<Process::PresetTree>);
  CHECK(std::is_move_constructible_v<Process::PresetTree>);
}
