#include <Process/Dataflow/ControlWidgets.hpp>

#include <Crousti/GpuUtils.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>

#include <avnd/wrappers/controls.hpp>
#include <catch2/catch_test_macros.hpp>
#include <halp/dynamic_combobox.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

namespace
{
using Update = void(std::vector<std::string>);

template <typename Callback>
struct Choice
{
  enum widget
  {
    combobox
  };
  struct range
  {
    std::array<std::string_view, 3> values{"A", "B", "C"};
    int init{};
  };
  int value{};
  Callback update_items{};
};
static_assert(avnd::dynamic_items_parameter<Choice<Update*>>);

struct NamedChoice
{
  enum widget
  {
    combobox
  };
  struct range
  {
    std::array<std::pair<const char*, const char*>, 1> values{{{"old", "old"}}};
    const char* init{"old"};
  };
  std::string value;
  std::function<Update> update_items;
};

struct Choices
{
  struct
  {
    Choice<std::function<Update>> index;
    Choice<Update*> raw;
    NamedChoice name;
    halp::dynamic_combobox<"Helper"> helper;
  } inputs;
};

struct Model
{
  Process::ComboBox index{
      {{"A", 0}, {"B", 1}, {"C", 2}}, 0, "Index", Id<Process::Port>{0}, nullptr};
  Process::ComboBox raw{{{"A", 0}}, 0, "Raw", Id<Process::Port>{1}, nullptr};
  Process::ComboBox name{
      {{"old", std::string("old")}},
      std::string("old"),
      "Name",
      Id<Process::Port>{2},
      nullptr};

  Process::ComboBox helper{{{"-", 0}}, 0, "Helper", Id<Process::Port>{3}, nullptr};

  auto avnd_input_idx_to_model_ports(int i)
  {
    return std::array{std::array{&index, &raw, &name, &helper}[i]};
  }
};

struct Parent
{
  oscr::DynamicItems<Choices> dynamicItems;
  std::shared_ptr<Choices> renderer() const
  {
    auto state = std::make_shared<Choices>();
    oscr::prepareNewState(state, *this);
    return state;
  }
};

void deliver()
{
  QCoreApplication::sendPostedEvents(QCoreApplication::instance(), QEvent::MetaCall);
}
}

TEST_CASE(
    "Processor choices update the widget without editing the inlet", "[avnd][combobox]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    Model model;
    auto& combo = model.index;
    combo.setValue(2);
    const auto saved = toJson(combo);
    const auto binary = DataStreamReader::marshall(combo);
    int changes{};
    QObject::connect(
        &combo, &Process::ControlInlet::valueChanged, &combo, [&] { ++changes; });
    const auto steps = doc->commandStack().size();
    std::unique_ptr<score::ComboBox> widget{
        WidgetFactory::ComboBox::make_widget(combo, doc->context(), nullptr, &combo)};
    REQUIRE(widget->currentIndex() == 2);

    Parent parent;
    parent.dynamicItems.init(model);
    auto state = parent.renderer();
    CHECK(state->inputs.raw.update_items == nullptr);
    REQUIRE(state->inputs.index.update_items);
    REQUIRE(state->inputs.helper.update_items);
    state->inputs.helper.update_items({"foo", "bar"});
    state->inputs.index.update_items({"B", "A"});
    deliver();
    CHECK(model.helper.valueAtIndex(1) == ossia::value{1});
    CHECK(widget->count() == 2);
    CHECK(widget->itemText(0) == "B");
    CHECK(widget->currentIndex() == -1);
    CHECK(combo.value() == ossia::value{2});
    CHECK(toJson(combo) == saved);
    CHECK(DataStreamReader::marshall(combo) == binary);
    state->inputs.index.update_items({"C", "B", "A"});
    deliver();
    CHECK(widget->currentText() == "A");
    CHECK(combo.valueAtIndex(2) == ossia::value{2});
    CHECK(changes == 0);
    CHECK(toJson(combo) == saved);
    CHECK(doc->commandStack().size() == steps);
  });
}

TEST_CASE("Only the first live GPU state publishes choices", "[avnd][combobox]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Model model;
    Parent parent;
    parent.dynamicItems.init(model);
    auto first = parent.renderer();
    auto second = parent.renderer();
    second->inputs.index.update_items({"second"});
    deliver();
    CHECK(model.index.count() == 3);
    first->inputs.index.update_items({"first"});
    second->inputs.index.update_items({"second"});
    deliver();
    CHECK(model.index.getValues().front().first == "first");
    first->inputs.index.update_items({"retired"});
    first.reset();
    deliver();
    CHECK(model.index.getValues().front().first == "first");
    second->inputs.index.update_items({"next"});
    deliver();
    CHECK(model.index.getValues().front().first == "next");
    second->inputs.index.update_items({"obsolete"});
    parent.dynamicItems.disconnect();
    deliver();
    CHECK(model.index.getValues().front().first == "next");
  });
}

TEST_CASE(
    "CPU choices preserve a saved name through reorder and omission", "[avnd][combobox]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Model model;
    auto& combo = model.name;
    combo.setValue(std::string("saved"));
    const auto saved = toJson(combo);
    oscr::DynamicItems<Choices> binding;
    binding.init(model);
    auto state = std::make_shared<Choices>();
    binding.connect(*state, state);
    auto& publish = state->inputs.name.update_items;
    REQUIRE(publish);
    publish({"saved", "other"});
    deliver();
    CHECK(combo.indexOfValue(combo.value()) == 0);
    publish({"other", "saved"});
    deliver();
    CHECK(combo.indexOfValue(combo.value()) == 1);
    publish({"missing", "other"});
    deliver();
    CHECK(combo.indexOfValue(combo.value()) == 2);
    CHECK(combo.valueAtIndex(0) == ossia::value{std::string("missing")});
    CHECK(toJson(combo) == saved);
  });
}
