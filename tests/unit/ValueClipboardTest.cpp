// Copying a value puts it on the clipboard twice: exactly, as score data, and
// as readable text. Pasting reads either back and fits it to its target.

#include <State/MessageListSerialization.hpp>
#include <State/ValueClipboard.hpp>

#include <score_test/App.hpp>

#include <ossia/network/domain/domain.hpp>

#include <QApplication>
#include <QClipboard>
#include <QMimeData>

#include <memory>

#include <catch2/catch_test_macros.hpp>

namespace
{
using vlist = std::vector<ossia::value>;

std::vector<ossia::value> everyType()
{
  ossia::value_map_type map;
  map.emplace_back("a", 1);
  map.emplace_back("b", std::string{"x"});
  return {
      ossia::value{0.25f},
      ossia::value{-3},
      ossia::value{ossia::vec2f{1.f, -2.5f}},
      ossia::value{ossia::vec3f{0.1f, 0.2f, 0.3f}},
      ossia::value{ossia::vec4f{1.f, 0.5f, 0.f, 1.f}},
      ossia::value{ossia::impulse{}},
      ossia::value{true},
      ossia::value{false},
      ossia::value{std::string{"hello \"world\"\nsecond line"}},
      ossia::value{std::string{""}},
      ossia::value{vlist{1, 2.5f, std::string{"s"}, vlist{true, 2.f}}},
      ossia::value{vlist{}},
      ossia::value{std::move(map)},
  };
}

std::unique_ptr<QMimeData> textOnly(const QString& text)
{
  auto m = std::make_unique<QMimeData>();
  m->setText(text);
  return m;
}
}

TEST_CASE("every value type round-trips through score's clipboard data", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto values = everyType();
    values.push_back(vlist{ossia::vec2f{1.f, 2.f}, ossia::vec4f{}, ossia::impulse{}});
    for(const auto& v : values)
    {
      INFO(State::valueClipboardText(v).toStdString());
      QMimeData mime;
      State::setValueMimeData(mime, v);
      REQUIRE(mime.hasFormat(score::mime::value()));
      auto back = State::valueFromMimeData(&mime);
      REQUIRE(back);
      CHECK(back->get_type() == v.get_type());
      CHECK(*back == v);
    }
  });
}

TEST_CASE("every value type reads back from its text alone", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    for(const auto& v : everyType())
    {
      INFO(State::valueClipboardText(v).toStdString());
      const auto text = State::valueClipboardText(v);
      if(text.trimmed().isEmpty())
      {
        CHECK(v == ossia::value{std::string{}});
        continue;
      }
      auto mime = textOnly(text);
      auto parsed = State::valueFromMimeData(mime.get());
      REQUIRE(parsed);
      auto fit = State::conformValue(*parsed, v, {}, ossia::bounding_mode::FREE);
      REQUIRE(fit);
      CHECK(fit->get_type() == v.get_type());
      CHECK(*fit == v);
    }
  });
}

TEST_CASE("the text of a value is what a person would write", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    CHECK(State::valueClipboardText(0.5f) == "0.5");
    CHECK(State::valueClipboardText(1.f) == "1.0");
    CHECK(State::valueClipboardText(3) == "3");
    CHECK(State::valueClipboardText(true) == "true");
    CHECK(State::valueClipboardText(std::string{"plain words"}) == "plain words");
    CHECK(State::valueClipboardText(ossia::vec2f{1.f, 0.5f}) == "[1.0, 0.5]");
    CHECK(State::valueClipboardText(ossia::impulse{}) == "impulse");
    CHECK(State::valueClipboardText(ossia::value{}).isEmpty());
  });
}

TEST_CASE("pasted text is parsed as a value, else kept as a string", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    using State::parseValueText;
    CHECK(*parseValueText("0.5") == ossia::value{0.5f});
    CHECK(*parseValueText(" 12 ") == ossia::value{12});
    CHECK(*parseValueText("false") == ossia::value{false});
    CHECK(*parseValueText("[1, 2.5]") == ossia::value{vlist{1, 2.5f}});
    CHECK(*parseValueText("\"quoted\"") == ossia::value{std::string{"quoted"}});
    CHECK(*parseValueText("two words") == ossia::value{std::string{"two words"}});
    CHECK(*parseValueText("12 apples") == ossia::value{std::string{"12 apples"}});
    CHECK_FALSE(parseValueText(""));
    CHECK_FALSE(parseValueText(" \n "));
  });
}

TEST_CASE("other score data on the clipboard is not a value", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QMimeData nodes;
    nodes.setData("application/x-score-nodelist", "[]");
    nodes.setText("dev:/a");
    CHECK_FALSE(State::valueFromMimeData(&nodes));

    QMimeData one;
    State::MessageList ml{State::Message{
        State::AddressAccessor{*State::Address::fromString("dev:/a")}, ossia::value{4}}};
    Mime<State::MessageList>::Serializer{one}.serialize(ml);
    CHECK_FALSE(State::valueFromMimeData(&one));

    QMimeData two;
    ml.push_back(ml.front());
    Mime<State::MessageList>::Serializer{two}.serialize(ml);
    CHECK_FALSE(State::valueFromMimeData(&two));

    QMimeData broken;
    broken.setData(score::mime::value(), "not json");
    CHECK_FALSE(State::valueFromMimeData(&broken));

    CHECK_FALSE(State::valueFromMimeData(nullptr));
    QMimeData empty;
    CHECK_FALSE(State::valueFromMimeData(&empty));
  });
}

TEST_CASE("a pasted value takes the type and range of its target", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    using State::conformValue;
    const auto clip = ossia::bounding_mode::CLIP;
    const auto unit = ossia::make_domain(0.f, 1.f);

    CHECK(*conformValue(0.5f, 0.f, unit, clip) == ossia::value{0.5f});
    CHECK(*conformValue(7.f, 0.f, unit, clip) == ossia::value{1.f});
    CHECK(*conformValue(7.f, 0.f, unit, ossia::bounding_mode::FREE) == ossia::value{7.f});
    CHECK(*conformValue(2, 0.f, {}, clip) == ossia::value{2.f});
    CHECK(conformValue(0.75f, 0, {}, clip)->get_type() == ossia::val_type::INT);
    CHECK(*conformValue(std::string{"0.5"}, 0.f, unit, clip) == ossia::value{0.5f});
    CHECK(*conformValue(std::string{"true"}, false, {}, clip) == ossia::value{true});
    CHECK(conformValue(3.f, std::string{}, {}, clip)->get_type() == ossia::val_type::STRING);
    CHECK(*conformValue(5, ossia::impulse{}, {}, clip) == ossia::value{ossia::impulse{}});
    CHECK(conformValue(vlist{1, 2}, ossia::vec2f{}, {}, clip)->get_type()
          == ossia::val_type::VEC2F);

    CHECK_FALSE(conformValue(std::string{"abc"}, 0.f, unit, clip));
    CHECK_FALSE(conformValue(std::string{"abc"}, ossia::vec3f{}, {}, clip));
    CHECK_FALSE(conformValue(ossia::value{}, 0.f, unit, clip));

    const auto choices = ossia::make_domain(
        vlist{std::string{"a"}, std::string{"b"}});
    CHECK(*conformValue(std::string{"b"}, std::string{"a"}, choices, clip)
          == ossia::value{std::string{"b"}});
    CHECK_FALSE(conformValue(std::string{"c"}, std::string{"a"}, choices, clip));
  });
}

TEST_CASE("a copied value is on the system clipboard as data and as text", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const ossia::value v{ossia::vec3f{1.f, 2.f, 3.f}};
    State::copyValueToClipboard(v);
    auto* cb = QApplication::clipboard();
    CHECK(cb->text() == "[1.0, 2.0, 3.0]");
    auto back = State::valueFromClipboard();
    REQUIRE(back);
    CHECK(*back == v);

    cb->setText("0.125");
    CHECK(*State::valueFromClipboard() == ossia::value{0.125f});
  });
}
