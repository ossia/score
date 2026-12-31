#pragma once
#include <Process/Dataflow/WidgetInlets.hpp>

#include <QCoreApplication>
#include <QPointer>

#include <avnd/concepts/dynamic_items.hpp>
#include <avnd/introspection/input.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

namespace oscr
{
template <typename F>
using is_dynamic_combo
    = std::bool_constant<avnd::control_port<F> && avnd::dynamic_items_parameter<F>>;

template <typename Node>
using dynamic_combos = avnd::predicate_introspection<
    typename avnd::inputs_type<Node>::type, is_dynamic_combo>;

// Type-only inputs cannot be accessed through get_inputs.
template <typename Node>
struct DynamicItems
{
  void init(auto&) { }
  void connect(Node&, const auto&) const { }
  void disconnect() { }
};

template <typename Node>
  requires(!avnd::inputs_is_type<Node> && dynamic_combos<Node>::size > 0)
struct DynamicItems<Node>
{
  using Fields = dynamic_combos<Node>;
  struct Binding
  {
    // Resolved and accessed only on the GUI thread, never via a model pointer
    // in the renderer (which can even be rebuilt during document teardown).
    std::array<QPointer<Process::ComboBox>, Fields::size> combos;
    // Only touched when creating states on the rendering thread.
    std::vector<std::weak_ptr<void>> states;
  };
  std::shared_ptr<Binding> binding;

  void init(auto& model)
  {
    binding = std::make_shared<Binding>();
    for(std::size_t i = 0; i < Fields::size; ++i)
    {
      auto ports = model.avnd_input_idx_to_model_ports(Fields::index_to_field_index(i));
      if(ports.size() == 1)
        binding->combos[i] = qobject_cast<Process::ComboBox*>(ports[0]);
    }
  }

  void disconnect()
  {
    if(binding)
      binding->combos = {};
  }

  template <bool Names>
  static void display(Process::ComboBox& combo, std::vector<std::string> items)
  {
    // Keep an authored alias visible even if the current configuration omits it.
    if constexpr(Names)
    {
      if(const auto* name = combo.value().target<std::string>();
         name && std::ranges::find(items, *name) == items.end())
        items.push_back(*name);
    }

    Process::ComboBox::Alternatives alts;
    alts.reserve(items.size());
    for(std::size_t i = 0; i < items.size(); ++i)
    {
      const auto label = QString::fromStdString(items[i]);
      if constexpr(Names)
        alts.emplace_back(label, std::move(items[i]));
      else
        alts.emplace_back(label, int(i));
    }
    combo.setExecutionAlternatives(std::move(alts));
  }

  void connect(Node& eff, std::weak_ptr<void> state) const
  {
    if(!binding)
      return;

    // A render list (or an output pass) can have its own processor. The first
    // live state owns the list, independent of worker completion order. Take a
    // snapshot so final delivery never has to consult the live render graph.
    auto& states = binding->states;
    std::erase_if(states, [](const auto& s) { return s.expired(); });
    Fields::for_all_n2(
        avnd::get_inputs<Node>(eff),
        [&]<typename F, std::size_t I>(F& field, avnd::predicate_index<I>, auto) {
      auto publish = [weak = std::weak_ptr{binding}, state,
                      earlier = states](std::vector<std::string> items) {
        if(std::ranges::any_of(earlier, [](const auto& s) { return !s.expired(); }))
          return;
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [weak, state, items = std::move(items)]() mutable {
          auto b = weak.lock();
          if(b && !state.expired() && b->combos[I])
            display<avnd::string_parameter<F>>(*b->combos[I], std::move(items));
        }, Qt::QueuedConnection);
      };
      // A raw function pointer also satisfies dynamic_items_parameter, but
      // cannot own a binding. Leave its static fallback alone.
      if constexpr(requires { field.update_items = std::move(publish); })
        field.update_items = std::move(publish);
    });
    states.push_back(std::move(state));
  }
};
}
