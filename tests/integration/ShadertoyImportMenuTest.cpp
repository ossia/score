#include <score_test/App.hpp>

#include <score/actions/MenuManager.hpp>

#include <QMenu>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Import Shadertoy shader is in the File menu", "[integration][menu][shadertoy]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& file = ctx.menus.get().at(score::Menus::File());
    REQUIRE(file.menu() != nullptr);

    const auto entries = file.menu()->actions();
    int import = -1;
    int lastSeparator = -1;
    for(int i = 0; i < entries.size(); i++)
    {
      if(entries[i]->isSeparator())
        lastSeparator = i;
      else if(entries[i]->text().contains("Shadertoy", Qt::CaseInsensitive))
        import = i;
    }

    REQUIRE(import >= 0);
    CHECK(entries[import]->text().contains("Import", Qt::CaseInsensitive));
    CHECK(entries[import]->isEnabled());
    REQUIRE(lastSeparator >= 0);
    CHECK(import < lastSeparator);
  });
}
