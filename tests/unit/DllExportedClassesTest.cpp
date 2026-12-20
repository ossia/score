// With the MSVC ABI, an exported class defines all its members in its DLL,
// including the implicit ones and those of the class templates it derives
// from: each of these classes must not declare a member it cannot define.
// Checked here on every platform, where nothing else instantiates them.

#include <Process/PresetTree.hpp>

#include <Scenario/Document/Components/IntervalComponent.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>

#include <Gfx/Graph/ShaderCache.hpp>

#include <catch2/catch_test_macros.hpp>

#include <type_traits>

// What exporting LocalTree::IntervalComponent, a class derived from it,
// defines: every member, context() included, which its system does not have.
template class Scenario::IntervalComponent<
    score::GenericComponent<const score::DocumentContext>>;

TEST_CASE("Exported classes that own move-only state cannot be copied", "[dll]")
{
  // Node holds its children by unique_ptr
  CHECK_FALSE(std::is_copy_constructible_v<Process::PresetTree>);
  CHECK_FALSE(std::is_copy_assignable_v<Process::PresetTree>);
  CHECK(std::is_move_constructible_v<Process::PresetTree>);

  // One Baker per backend, held by unique_ptr
  CHECK_FALSE(std::is_copy_constructible_v<score::gfx::ShaderCache>);
  CHECK_FALSE(std::is_copy_assignable_v<score::gfx::ShaderCache>);
}

TEST_CASE(
    "The forwarding constructor of a scenario component does not copy or move",
    "[dll]")
{
  // Its base is a QObject: the forwarding constructor of
  // HierarchicalScenarioComponent must not be taken for the move constructor
  // (the implicit one is deleted, so ignored) nor for the copy constructor.
  CHECK_FALSE(std::is_move_constructible_v<Execution::ScenarioComponent>);
  CHECK_FALSE(std::is_copy_constructible_v<Execution::ScenarioComponent>);
  CHECK_FALSE(std::is_move_constructible_v<Execution::ScenarioComponentHierarchy>);
  CHECK(std::is_constructible_v<
        Execution::ScenarioComponent, Scenario::ProcessModel&,
        const Execution::Context&, QObject*>);
}
