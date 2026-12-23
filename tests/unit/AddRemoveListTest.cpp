#include <score/widgets/AddRemoveList.hpp>

#include <QLineEdit>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

TEST_CASE("A channel list reports a change of its count both ways", "[widgets][audio]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::AddRemoveList list{"out ", {"left", "right", "sub", "rear"}, nullptr};
    std::vector<QStringList> reported;
    QObject::connect(&list, &score::AddRemoveList::changed, &list, [&] {
      reported.push_back(list.content());
    });

    list.setCount(2);
    REQUIRE(!reported.empty());
    CHECK(reported.back() == QStringList{"left", "right"});

    reported.clear();
    list.setCount(3);
    REQUIRE(!reported.empty());
    CHECK(reported.back() == QStringList{"left", "right", "out 3"});

    reported.clear();
    list.setCount(3);
    CHECK(reported.empty());

    // Once for all of them, and without opening an editor, which would take the
    // focus of the field the count is typed in.
    list.show();
    list.setCount(64);
    CHECK(reported.size() == 1);
    CHECK(list.count() == 64);
    CHECK(list.findChildren<QLineEdit*>().isEmpty());
  });
}

TEST_CASE("A channel added to a list does not take a name in use", "[widgets][audio]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::AddRemoveList list{"out ", {"out 2"}, nullptr};
    list.setCount(3);
    CHECK(list.content() == QStringList{"out 2", "out 2_", "out 3"});
  });
}
