#include <score/widgets/AddRemoveList.hpp>

#include <QLineEdit>
#include <QSpinBox>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Keyboard.hpp>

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

TEST_CASE("The count typed over a list of names", "[widgets][audio]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QStringList names;
    for(int i = 0; i < 16; i++)
      names << QStringLiteral("mic %1").arg(QChar('a' + i));

    score::AddRemoveList list{"input ", names, nullptr};
    QSpinBox field;
    list.setCountField(field);
    list.load(names, 16);
    REQUIRE(field.value() == 16);

    std::vector<QStringList> reported;
    QObject::connect(&list, &score::AddRemoveList::changed, &list, [&] {
      reported.push_back(list.content());
    });

    auto* line = field.findChild<QLineEdit*>();
    REQUIRE(line);
    line->selectAll();
    score::test::keyClicks(field, "64");
    CHECK(line->text() == "64");
    CHECK(reported.empty());
    CHECK(list.content() == names);
    score::test::keyClick(field, Qt::Key_Return);

    REQUIRE(reported.size() == 1);
    REQUIRE(reported.front().size() == 64);
    CHECK(reported.front().mid(0, 16) == names);
    CHECK(reported.front().at(16) == "input 17");
    CHECK(reported.front() == list.content());
  });
}

TEST_CASE("Showing the saved names is no edit", "[widgets][audio]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const QStringList names{"left", "right", "sub", "rear"};
    score::AddRemoveList list{"output ", names, nullptr};
    QSpinBox field;
    list.setCountField(field);

    int edits = 0;
    QObject::connect(&list, &score::AddRemoveList::changed, &list, [&] { edits++; });
    QObject::connect(
        &field, qOverload<int>(&QSpinBox::valueChanged), &list, [&] { edits++; });

    // Fewer ports by default than names
    list.load(names, 2);
    CHECK(list.content() == names);
    CHECK(field.value() == 4);

    // More of them
    list.load(names, 6);
    CHECK(list.content() == names + QStringList{"output 5", "output 6"});
    CHECK(field.value() == 6);

    list.load(names, 2);
    CHECK(list.content() == names);
    CHECK(field.value() == 4);
    CHECK(edits == 0);

    field.setValue(2);
    CHECK(list.content() == QStringList{"left", "right"});
    CHECK(edits == 2);
  });
}
