#pragma once
#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Dataflow/PortItem.hpp>

#include <Control/Layout.hpp>
#include <Crousti/CurveRow.hpp>
#include <Crousti/LineEditRow.hpp>
#include <Crousti/MessageBus.hpp>
#include <Crousti/ControlViews.hpp>
#include <Crousti/Painter.hpp>
#include <Crousti/ProcessModel.hpp>
#include <Crousti/UiEdits.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/layouts/GraphicsBoxLayout.hpp>
#include <score/graphics/layouts/GraphicsGridLayout.hpp>
#include <score/graphics/layouts/GraphicsSplitLayout.hpp>
#include <score/graphics/layouts/GraphicsStripDetailLayout.hpp>
#include <score/graphics/layouts/GraphicsTabLayout.hpp>
#include <score/graphics/layouts/LayoutSelection.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/graphics/widgets/QGraphicsCombo.hpp>
#include <score/graphics/widgets/QGraphicsEnum.hpp>
#include <score/graphics/widgets/QGraphicsLineEdit.hpp>
#include <score/tools/File.hpp>

#include <Crousti/HostServices.hpp>

#include <avnd/common/aggregates.hpp>
#include <avnd/common/enum_reflection.hpp>

#include <QClipboard>
#include <QFileInfo>
#include <QMimeData>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QFontMetricsF>
#include <avnd/concepts/file_port.hpp>
#include <avnd/concepts/folder_items.hpp>
#include <avnd/concepts/layout.hpp>
#include <avnd/concepts/midifile.hpp>
#include <avnd/concepts/soundfile.hpp>
#include <halp/layout.hpp>

#include <limits>
#include <optional>

namespace oscr
{
template <typename Item>
concept recursive_container_layout
    = avnd::container_layout<Item> || avnd::hbox_layout<Item> || avnd::group_layout<Item>
      || avnd::vbox_layout<Item> || avnd::split_layout<Item> || avnd::grid_layout<Item>
      || avnd::tab_layout<Item> || avnd::section_layout<Item>
      || avnd::table_layout<Item> || avnd::strip_detail_layout<Item>;

template <typename Info>
struct MessageBusUi
{
};
template <typename Info>
  requires requires { sizeof(typename Info::ui::bus); }
struct MessageBusUi<Info>
{
  typename Info::ui::bus bus;
};

template <typename Info, typename RootLayout>
struct RootItem
    : RootLayout
    , MessageBusUi<Info>
{
  using RootLayout::RootLayout;
  //! The widgets and their bindings refer to ui, a member destroyed before
  //! ~QGraphicsItem deletes the child items: they go first, in the order of a
  //! rebuild, so that a gesture they end still reaches a live ui.
  ~RootItem()
  {
    delete uiConnections;
    uiConnections = nullptr;
    const auto children = this->childItems();
    for(auto* item : children)
      delete item;
  }

  typename Info::ui ui;
  //! Context object of the connections to the current UI build's widgets;
  //! deleted on rebuild.
  QObject* uiConnections{};
  //! What the ui edits through set; kept across rebuilds, as a gesture may be
  //! under way
  UiEdits* uiEdits{};
};

template <typename Item>
static auto createRecursiveLayout(QGraphicsItem* parent)
{
  if constexpr(avnd::container_layout<Item>)
  {
    return new score::GraphicsLayout{parent};
  }
  else if constexpr(avnd::hbox_layout<Item> || avnd::group_layout<Item>)
  {
    return new score::GraphicsHBoxLayout{parent};
  }
  else if constexpr(avnd::vbox_layout<Item>)
  {
    return new score::GraphicsVBoxLayout{parent};
  }
  else if constexpr(avnd::section_layout<Item>)
  {
    return new score::GraphicsSectionLayout{parent};
  }
  else if constexpr(avnd::table_layout<Item>)
  {
    return new score::GraphicsTableLayout{parent};
  }
  else if constexpr(avnd::strip_detail_layout<Item>)
  {
    return new score::GraphicsStripDetailLayout{parent};
  }
  else if constexpr(avnd::split_layout<Item>)
  {
    return new score::GraphicsSplitLayout{parent};
  }
  else if constexpr(avnd::grid_layout<Item>)
  {
    if constexpr(requires { Item::columns(); })
    {
      return new score::GraphicsGridColumnsLayout{parent};
    }
    else if constexpr(requires { Item::rows(); })
    {
      return new score::GraphicsGridRowsLayout{parent};
    }
  }
  else if constexpr(avnd::tab_layout<Item>)
  {
    return new score::GraphicsTabLayout{parent};
  }
  else if constexpr(avnd::has_layout<Item>)
  {
    return new score::GraphicsLayout{parent};
  }
  else
  {
    // static_assert(Item::no_layout_provided);
    return new score::GraphicsVBoxLayout{parent};
  }
}

template <typename Item>
static void setupRecursiveLayout(auto* new_l)
{
  if constexpr(avnd::grid_layout<Item>)
  {
    if constexpr(requires { Item::columns(); })
    {
      new_l->setColumns(Item::columns());
    }
    else if constexpr(requires { Item::rows(); })
    {
      new_l->setRows(Item::rows());
    }
  }
  else if constexpr(avnd::section_layout<Item>)
  {
    // Defaults a plugin can override with halp_meta(padding / spacing)
    new_l->setPadding(6.);
    new_l->setSpacing(4.);
    if constexpr(requires { Item::name(); })
    {
      const std::string_view name = Item::name();
      new_l->setTitle(QString::fromUtf8(name.data(), qsizetype(name.size())));
    }
  }
  else if constexpr(avnd::table_layout<Item>)
  {
    // Defaults a plugin can override with halp_meta(padding / spacing)
    new_l->setPadding(4.);
    new_l->setSpacing(6.);
    if constexpr(requires { Item::name(); })
    {
      const std::string_view name = Item::name();
      new_l->setTitle(QString::fromUtf8(name.data(), qsizetype(name.size())));
    }
    if constexpr(requires { Item::columns(); })
    {
      QStringList titles;
      for(std::string_view t : Item::columns())
        titles.push_back(QString::fromUtf8(t.data(), qsizetype(t.size())));
      new_l->setColumnTitles(std::move(titles));
    }
  }
  else if constexpr(avnd::tab_layout<Item>)
  {
    if constexpr(avnd::tag_hide_tabs<Item>)
      new_l->setTabBarVisible(false);
    if constexpr(requires { Item::fit_current_page; })
      new_l->setFitCurrentPage(true);
    [=]<typename... Ts>(avnd::typelist<Ts...> args) {
      (new_l->addTab(Ts::name()), ...);
    }(avnd::as_typelist<Item>{});
  }
}

template <typename T>
struct pmf_member_type;
template <typename T, typename V>
struct pmf_member_type<V T::*>
{
  using type = V;
};

template <typename T>
using pmf_member_type_t = typename pmf_member_type<T>::type;

template <typename T>
struct SetGUIValue
{
  const score::DocumentContext& ctx;
  void operator()(const ossia::value& v, auto& dst) const
  {
    T p;
    oscr::from_ossia_value(p, v, dst);
  }
};

// File & folder ports: paths are stored in the document as templates
// (<PROJECT>:..., <LIBRARY>:..., or document-relative); resolve them so the
// ui items always receive a usable absolute path.
template <typename T>
  requires(
      avnd::soundfile_port<T> || avnd::midifile_port<T> || avnd::file_port<T>
      || requires { T::widget::folder; })
struct SetGUIValue<T>
{
  const score::DocumentContext& ctx;
  void operator()(const ossia::value& v, auto& dst) const
  {
    T p;
    if(auto str = v.target<std::string>(); str && !str->empty())
      oscr::from_ossia_value(
          p,
          ossia::value{
              score::locateFilePath(QString::fromStdString(*str), ctx).toStdString()},
          dst);
    else
      oscr::from_ossia_value(p, v, dst);
  }
};

// The inverse of SetGUIValue: an item hands back the absolute path it was
// given, and the document must keep storing a template, or the project stops
// being relocatable. Non-file ports pass through untouched.
template <typename T>
struct GetGUIValue
{
  const score::DocumentContext& ctx;
  ossia::value operator()(ossia::value v) const { return v; }
};

template <typename T>
  requires(
      avnd::soundfile_port<T> || avnd::midifile_port<T> || avnd::file_port<T>
      || requires { T::widget::folder; })
struct GetGUIValue<T>
{
  const score::DocumentContext& ctx;
  ossia::value operator()(ossia::value v) const
  {
    if(auto str = v.target<std::string>(); str && !str->empty())
      return ossia::value{
          score::relativizeFilePath(QString::fromStdString(*str), ctx).toStdString()};
    return v;
  }
};

//! Index of an enumerator in its enum (the port's order), whatever its value
template <typename V>
static constexpr int entryIndex(V v) noexcept
{
  if constexpr(std::is_enum_v<V>)
  {
    constexpr auto values = avnd::enum_values<V>();
    for(std::size_t i = 0; i < values.size(); ++i)
      if(values[i] == v)
        return int(i);
    return -1;
  }
  else
  {
    return static_cast<int>(v);
  }
}

//! A layout item's presentation (halp::look), in score's terms.
template <typename Item>
static Process::ControlPresentation controlPresentation()
{
  Process::ControlPresentation p;
  if constexpr(requires {
                 { Item::presentation } -> std::convertible_to<halp::look>;
               })
  {
    constexpr halp::look look = Item::presentation;
    if(look.label[0] != 0)
      p.label = QString::fromUtf8(look.label);
    p.labelVisible = !look.hide_label;
    if(look.size == halp::control_size::compact)
      p.size = score::ControlSize::Small;
    else if(look.size == halp::control_size::large)
      p.size = score::ControlSize::Large;
    p.valueOnHover = look.value == halp::value_display::hover;
    if(look.widget == halp::control_widget::knob)
      p.widget = Process::ControlPresentation::Widget::Knob;
    else if(look.widget == halp::control_widget::combo)
      p.widget = Process::ControlPresentation::Widget::Combo;
    else if(look.widget == halp::control_widget::none)
      p.widget = Process::ControlPresentation::Widget::None;
  }
  return p;
}

template <typename Info>
struct LayoutBuilder final : Process::LayoutBuilderBase
{
  using inputs_type = typename avnd::input_introspection<Info>::type;
  using outputs_type = typename avnd::output_introspection<Info>::type;
  inputs_type temp_inputs{};
  outputs_type temp_outputs{};

  typename Info::ui* rootUi{};
  //! Context object of the connections to this build's widgets.
  QObject* connections{};
  UiEdits* uiEdits{};

  //! Depth in titled tables: controls there hide their labels
  int tableDepth{};

  //! Named selections, and the one each selecting table drives
  std::map<std::string, std::shared_ptr<score::LayoutSelection>, std::less<>> selections;
  std::map<score::GraphicsTableLayout*, std::shared_ptr<score::LayoutSelection>>
      tableSelections;

  //! One queued geometry refresh per native row, owned by this UI build.
  std::map<QGraphicsItem*, QTimer*> dependentRelayouts;

  std::shared_ptr<score::LayoutSelection> selectionNamed(std::string_view name)
  {
    auto it = selections.find(name);
    if(it == selections.end())
    {
      auto sel = std::make_shared<score::LayoutSelection>();
      // Stored on the root item, which survives UI rebuilds
      const QByteArray key = "layoutSelection:" + QByteArray{name.data(), qsizetype(name.size())};
      sel->current = context.property(key.constData()).toInt();
      sel->listeners.push_back(
          [ctx = &context, key](int i) { ctx->setProperty(key.constData(), i); });
      it = selections.emplace(std::string{name}, std::move(sel)).first;
    }
    return it->second;
  }

  //! Port_T is Process::ControlInlet or Process::ControlOutlet: a control a
  //! layout names is set up the same way whichever side it is on, the widget
  //! following the port's value.
  template <typename Port_T, typename Item>
  void setupControl(
      QGraphicsItem* parent, Port_T* port, const Process::ControlLayout& lay, Item& item)
  {
    if constexpr(requires { item.preview = Dataflow::CurvePreview{}; })
      if(lay.control)
        item.preview = Dataflow::curvePreview(*lay.control);
    if constexpr(requires { sizeof(Item::value); })
    {
      using avnd_port_type = pmf_member_type_t<decltype(item.model)>;
      SetGUIValue<avnd_port_type>{doc}(port->value(), item.value);
      // The context outlives a UI rebuild (e.g. a preset reloading the
      // ports); the widgets the lambda updates do not.
      QObject* const lifetime = connections ? connections : &context;
      if constexpr(requires { rootUi->on_control_update(); })
      {
        QObject::connect(
            port, &Port_T::valueChanged, lifetime,
            [rui = rootUi, layout = this->layout, &item, edits = uiEdits,
             &ctx = static_cast<const score::DocumentContext&>(this->doc)](
                const ossia::value& v) {
          SetGUIValue<avnd_port_type>{ctx}(v, item.value);

          {
            UiEdits::Reacting r{edits};
            rui->on_control_update();
          }
          layout->update();
        });
      }
      else
      {
        QObject::connect(
            port, &Port_T::valueChanged, lifetime,
            [layout = this->layout, &item,
             &ctx = static_cast<const score::DocumentContext&>(this->doc)](
                const ossia::value& v) {
          SetGUIValue<avnd_port_type>{ctx}(v, item.value);
          layout->update();
        });
      }

      // A custom item with an execution_value is given there what execution
      // gives the port, and nothing once execution stops: it shows it apart
      // from its value, which stays the one the user edits. on_control_update
      // is not called: the value it reacts to does not change.
      if constexpr(requires {
                     item.execution_value = std::optional<std::decay_t<decltype(item.value)>>{};
                   })
      {
        using value_type = std::decay_t<decltype(item.value)>;
        auto show = [layout = this->layout, &item](std::optional<value_type> v) {
          // Values stream in at the control rate: repaint only on a change
          if constexpr(requires { item.execution_value == v; })
            if(item.execution_value == v)
              return;
          item.execution_value = std::move(v);
          // A custom item repaints itself through the update its host gives it
          if constexpr(requires { bool(item.update); item.update(); })
          {
            if(item.update)
            {
              item.update();
              return;
            }
          }
          else if constexpr(requires { item.update(); })
          {
            item.update();
            return;
          }
          layout->update();
        };
        QObject::connect(
            port, &Port_T::executionValueChanged, lifetime,
            [show, &ctx = static_cast<const score::DocumentContext&>(this->doc)](
                const ossia::value& v) {
          value_type val{};
          SetGUIValue<avnd_port_type>{ctx}(v, val);
          show(std::move(val));
        });
        QObject::connect(
            port, &Port_T::executionReset, lifetime, [show] { show(std::nullopt); });
      }

      // An edit from the ui, in the document's history: the edits of one
      // gesture are one undo step (see UiEdits)
      if constexpr(requires { item.set = {}; })
      {
        item.set = [port, edits = uiEdits,
                    &ctx = static_cast<const score::DocumentContext&>(this->doc)](
                       const auto& val) {
          if(edits)
            edits->set(
                *port, GetGUIValue<avnd_port_type>{ctx}(oscr::to_ossia_value(val)));
        };
      }
    }

    if constexpr(requires { Item::dynamic_size; })
    {
      if(auto obj = dynamic_cast<score::ResizeableItem*>(parent))
      {
        if(auto edit = qgraphicsitem_cast<score::QGraphicsLineEdit*>(lay.control))
          QObject::connect(
              edit, &score::QGraphicsLineEdit::sizeChanged, obj,
              &score::ResizeableItem::childrenSizeChanged);
      }
    }
    if constexpr(requires { Item::width; })
    {
      if(auto edit = qgraphicsitem_cast<score::QGraphicsLineEdit*>(lay.control))
        edit->setTextWidth(Item::width());
      // A combobox whose entries change, e.g. the files of a folder: a width
      // of its own rather than the one of its first entries
      else if(auto combo = dynamic_cast<score::QGraphicsCombo*>(lay.control))
      {
        auto r = combo->boundingRect();
        r.setWidth(Item::width());
        combo->setRect(r);
        if(auto container = dynamic_cast<score::EmptyRectItem*>(lay.container))
          container->fitChildrenRect();
      }
    }
    // An enumeration shown as buttons, so many a row
    if constexpr(requires { Item::columns(); })
    {
      if(auto e = dynamic_cast<score::QGraphicsEnum*>(lay.control))
      {
        e->columns = Item::columns();
        e->updateRect();
        if(auto container = dynamic_cast<score::EmptyRectItem*>(lay.container))
          container->fitChildrenRect();
      }
    }
  }

  //! halp::enabled_when / visible_when, returned by Item::condition().
  //! Enums match on entryIndex.
  template <typename Item>
  void setupCondition(score::GraphicsLayout& lay, auto... recursive_members)
  {
    using Condition = decltype(Item::condition());
    const int index = avnd::index_in_struct(
        temp_inputs, recursive_members..., Condition::condition_control);
    auto& model = static_cast<const ProcessModel<Info>&>(this->proc);
    for(auto* base : model.avnd_input_idx_to_model_ports(index))
    {
      auto* port = qobject_cast<Process::ControlInlet*>(base);
      if(!port)
        continue;

      auto matches = [port](const ossia::value& v) {
        int idx = -1;
        if(auto* e = qobject_cast<Process::Enum*>(port))
          idx = e->indexOfValue(v);
        else if(auto* c = qobject_cast<Process::ComboBox*>(port))
          idx = c->indexOfValue(v);
        const bool is_choice = qobject_cast<Process::Enum*>(port)
                               || qobject_cast<Process::ComboBox*>(port);
        for(auto expected : Condition::condition_values())
        {
          if(is_choice ? idx == entryIndex(expected)
                       : ossia::convert<double>(v) == static_cast<double>(expected))
            return true;
        }
        return false;
      };
      auto apply = [&lay, matches](const ossia::value& v) {
        const bool on = matches(v);
        if constexpr(Condition::condition_hides)
        {
          lay.setVisible(on);
        }
        else
        {
          lay.setEnabled(on);
          lay.setOpacity(on ? 1. : 0.35);
        }
      };
      apply(port->value());
      // Scoped to the item, rebuilt on inlet change
      QObject::connect(port, &Process::ControlInlet::valueChanged, &lay, apply);
      break;
    }
  }

  template <typename Item>
  Process::ControlPresentation presentationFor() const
  {
    auto p = controlPresentation<Item>();
    if(tableDepth > 0 && !p.label)
      p.labelVisible = false;
    return p;
  }

  //! Whether the native widget of Field, as Item presents it, is a QGraphicsCombo
  template <typename Item, typename Field>
  static consteval bool shownAsCombo()
  {
    halp::control_widget look = halp::control_widget::automatic;
    if constexpr(requires {
                   { Item::presentation } -> std::convertible_to<halp::look>;
                 })
      look = halp::look{Item::presentation}.widget;
    if(look == halp::control_widget::none)
      return false;
    if constexpr(avnd::folder_items_parameter<Field>)
      return false;
    else
    {
      constexpr auto widget = avnd::get_widget<Field>().widget;
      return widget == avnd::widget_type::combobox
             || (widget == avnd::widget_type::choices
                 && look == halp::control_widget::combo);
    }
  }

  //! Native dependent controls: read model values, never mutate them while
  //! refreshing. Only a user's categorical edit resolves and records dependent
  //! values, together in UiEdits, so presets and undo do not create new edits.
  template <typename Field, typename Item>
  void setupDependentControl(
      Process::ControlInlet* port, const Process::ControlLayout& lay, Item& item)
  {
    using Models = decltype(Item::dependent_models());
    constexpr auto count = std::tuple_size_v<Models>;
    using Values = decltype(std::apply([](auto... member) {
      return std::tuple{(pmf_member_type_t<decltype(member)>{}.value)...};
    }, Item::dependent_models()));
    auto ports = std::make_shared<std::vector<Process::ControlInlet*>>();
    ports->reserve(count);
    std::apply([&](auto... member) {
      (addControlInlet(*ports, member), ...);
    }, Item::dependent_models());
    if(ports->size() != count)
      return;
    auto readValues = [ports, &doc = this->doc] {
      Values values{};
      [&]<std::size_t... I>(std::index_sequence<I...>) {
        (SetGUIValue<pmf_member_type_t<std::tuple_element_t<I, Models>>>{doc}(
             (*ports)[I]->value(), std::get<I>(values)), ...);
      }(std::make_index_sequence<count>{});
      return values;
    };
    auto* combo = dynamic_cast<score::QGraphicsCombo*>(lay.control);
    //! The value of each entry of the combo, or unlisted for the one showing a
    //! selection that the current choices do not offer.
    static constexpr int unlisted = std::numeric_limits<int>::min();
    std::shared_ptr<std::vector<int>> indices;
    //! The values when a scrub started: every step of it is a pick from there.
    std::shared_ptr<std::optional<Values>> gestureStart;
    if constexpr(Item::dependent_choices())
    {
      static_assert(
          shownAsCombo<Item, Field>(),
          "dependent_choices() needs a control shown as a combo box");
      SCORE_ASSERT(combo);
      indices = std::make_shared<std::vector<int>>();
      gestureStart = std::make_shared<std::optional<Values>>();
      // Replace the ordinary index binding, not the ordinary native widget.
      // The filtered visible index is not the port's global enum index.
      QObject::disconnect(combo, &score::QGraphicsCombo::sliderMoved, nullptr, nullptr);
      QObject::disconnect(combo, &score::QGraphicsCombo::sliderReleased, nullptr, nullptr);
      QObject::disconnect(combo, &score::QGraphicsCombo::valueEdited, nullptr, nullptr);
      QObject::disconnect(port, nullptr, combo, nullptr);
      combo->setEditable(false);
    }
    QObject* lifetime = connections ? connections : &context;
    auto& relayoutTimer = dependentRelayouts[layout];
    if(!relayoutTimer)
    {
      relayoutTimer = new QTimer{lifetime};
      relayoutTimer->setSingleShot(true);
      QObject::connect(
          relayoutTimer, &QTimer::timeout, relayoutTimer,
          [anchor = QPointer<score::ResizeableItem>{
               dynamic_cast<score::ResizeableItem*>(lay.container)}] {
        if(anchor)
          score::GraphicsLayout::relayoutAround(anchor.data());
      });
    }
    auto refresh = [lay, port, combo, indices, readValues, relayoutTimer] {
      const auto values = readValues();
      const auto label = Item::control_label(values);
      if(lay.label)
        lay.label->setText(QString::fromUtf8(label.data(), qsizetype(label.size())));
      if constexpr(Item::dependent_choices())
      {
        const auto choices = Item::control_choices(values);
        const int selected = Item::selected(values);
        QStringList names;
        indices->clear();
        int visibleIndex = -1;
        for(const auto& choice : choices)
        {
          if(choice.value == selected)
            visibleIndex = int(indices->size());
          indices->push_back(choice.value);
          names.push_back(QString::fromUtf8(choice.name.data(), qsizetype(choice.name.size())));
        }
        // A selection that the choices do not offer, e.g. from a preset or
        // from execution: shown as it is, after them, rather than as another.
        if(visibleIndex < 0)
        {
          visibleIndex = int(indices->size());
          indices->push_back(unlisted);
          // An enumeration's entries are its value's index
          auto* e = qobject_cast<Process::Enum*>(port);
          names.push_back(
              e && selected >= 0 && selected < std::ssize(e->values)
                  ? e->values[selected]
                  : displayText(
                        *port, ossia::value{selected}, QFontMetricsF{combo->font()},
                        220.));
        }
        if(names != combo->array)
        {
          combo->array = std::move(names);
          auto initialRect = combo->boundingRect();
          initialRect.setWidth(80.);
          combo->setRect(initialRect);
          combo->init();
          auto rect = combo->boundingRect();
          rect.setWidth(std::clamp(rect.width(), 80., 220.));
          combo->setRect(rect);
        }
        combo->setValue(visibleIndex);
        combo->update();
      }
      if(auto* container = dynamic_cast<score::EmptyRectItem*>(lay.container))
        container->fitChildrenRect();
      score::setLayoutExcluded(*lay.container, !Item::visible(values));
      // Tabs have not registered all their pages while controls are created.
      // Queue geometry until construction ends; restarting this row's timer
      // also coalesces the dependent writes of one categorical edit.
      relayoutTimer->start(0);
    };
    for(auto* dependency : *ports)
      QObject::connect(
          dependency, &Process::ControlInlet::valueChanged, lifetime,
          [refresh](const ossia::value&) { refresh(); });
    if constexpr(Item::dependent_choices())
    {
      QObject::connect(
          combo, &score::QGraphicsCombo::sliderMoved, lifetime,
          [combo, indices, gestureStart, readValues, ports, edits = uiEdits,
           &doc = this->doc] {
        const int index = combo->value();
        if(!edits || index < 0 || index >= int(indices->size()))
          return;
        // UiEdits groups the event or held-button drag automatically, including
        // a widget destroyed before its release (e.g. a preset rebuilding UI).
        combo->moving = true;
        // Each step of a scrub resolves from where it started, not from what
        // the previous step resolved: passing over an entry loses nothing.
        if(!*gestureStart)
          *gestureStart = readValues();
        const auto& start = **gestureStart;
        const int value = (*indices)[index];
        const auto after = value == unlisted ? start : Item::edited(start, value);
        const auto current = readValues();
        [&]<std::size_t... I>(std::index_sequence<I...>) {
          ([&] {
            if(std::get<I>(current) != std::get<I>(after))
              edits->set(*(*ports)[I],
                  GetGUIValue<pmf_member_type_t<std::tuple_element_t<I, Models>>>{doc}(
                      oscr::to_ossia_value(std::get<I>(after))));
          }(), ...);
        }(std::make_index_sequence<count>{});
      });
      QObject::connect(
          combo, &score::QGraphicsCombo::sliderReleased, lifetime,
          [combo, gestureStart, edits = uiEdits, refresh] {
        gestureStart->reset();
        if(combo->moving)
        {
          combo->moving = false;
          if(edits)
            edits->commit();
        }
        refresh();
      });
    }
    refresh();
  }

  //! What goes in the layout for a control: its row, or for a line edit that
  //! wraps its text, a row that gives it the width of its column.
  template <typename Item>
  static QGraphicsItem& rowOf(const Process::ControlLayout& lay)
  {
    if constexpr(requires { Item::dynamic_size; })
      if(auto edit = qgraphicsitem_cast<score::QGraphicsLineEdit*>(lay.control))
        return *new LineEditRow{*lay.container, *edit};
    if constexpr(requires { Item::curve_width(); Item::curve_height(); })
      if(auto* row = dynamic_cast<score::EmptyRectItem*>(lay.container))
        if(lay.control && Dataflow::curvePreview(*lay.control))
          return *new CurveRow{
              *row, *lay.control, {Item::curve_width(), Item::curve_height()}};
    return *lay.container;
  }

  template <typename Item>
  void createControl(Item& item, auto... member)
  {
    if constexpr(requires { ((inputs_type{}).*....*member); })
    {
      int index = avnd::index_in_struct(temp_inputs, member...);
      auto& proc = static_cast<const ProcessModel<Info>&>(this->proc);
      auto ports = proc.avnd_input_idx_to_model_ports(index);
      for(auto p : ports)
      {
        if(auto [port, qitem] = makeInlet(p, presentationFor<Item>()); port)
        {
          SCORE_ASSERT(qitem.container);
          setupControl(this->layout, port, qitem, item);
          setupItem(item, rowOf<Item>(qitem));
          if constexpr(requires { Item::dependent_models(); })
            setupDependentControl<
                std::remove_cvref_t<decltype(((inputs_type{}).*....*member))>>(
                port, qitem, item);
        }
        else if(auto lay = makePort(*p, presentationFor<Item>()); lay.container)
        {
          setupItem(item, *lay.container);
        }
      }
    }
    else if constexpr(requires { ((outputs_type{}).*....*member); })
    {
      int index = avnd::index_in_struct(temp_outputs, member...);
      auto& proc = static_cast<const ProcessModel<Info>&>(this->proc);
      auto ports = proc.avnd_output_idx_to_model_ports(index);
      for(auto p : ports)
      {
        if(auto [port, qitem] = makeOutlet(p, presentationFor<Item>()); port)
        {
          SCORE_ASSERT(qitem.container);
          setupControl(this->layout, port, qitem, item);
          setupItem(item, *qitem.container);
        }
        // An outlet without a widget, e.g. a value outlet: its port and name,
        // where the node would otherwise show a bare port on its side
        else if(auto lay = makePort(*p, presentationFor<Item>()); lay.container)
        {
          setupItem(item, *lay.container);
        }
      }
    }
    else
    {
      static_assert(sizeof...(member) < 0, "not_a_member_of_inputs_or_outputs");
    }
  }

  template <typename Item, typename T>
  void createWidget(Item& it, const T& member)
  {
    if constexpr(requires {
                   { member } -> std::convertible_to<std::string_view>;
                 })
    {
      auto res = makeLabel(member);
      setupItem(it, *res);
    }
    else if constexpr(requires {
                        { member.text } -> std::convertible_to<std::string_view>;
                      })
    {
      auto res = makeLabel(member.text);
      setupItem(it, *res);
    }
    else
    {
      createControl(it, member);
    }
  }

  template <typename Item, typename... T>
    requires(sizeof...(T) > 1)
  void createWidget(Item& item, T... recursive_members)
  {
    createControl(item, recursive_members...);
  }

  //! The strip cell being built, if any
  score::GraphicsStripCell* enclosingCell() const
  {
    score::GraphicsStripCell* cell{};
    for(auto* item = this->layout; item && !cell; item = item->parentItem())
      cell = dynamic_cast<score::GraphicsStripCell*>(item);
    return cell;
  }

  //! Files dropped on the enclosing strip cell set the port
  void acceptFileDrops(Process::FileChooserBase& port)
  {
    auto* cell = enclosingCell();
    if(!cell)
      return;

    // "Sound files (*.wav *.flac)" -> wav, flac. None: any file.
    QStringList extensions;
    static const QRegularExpression pattern{QStringLiteral("\\*\\.([A-Za-z0-9]+)")};
    for(auto it = pattern.globalMatch(port.filters()); it.hasNext();)
      extensions.push_back(it.next().captured(1).toLower());

    auto file_of = [extensions](const QMimeData& data) -> QString {
      for(const QUrl& url : data.urls())
      {
        if(!url.isLocalFile())
          continue;
        const QString path = url.toLocalFile();
        if(extensions.isEmpty()
           || extensions.contains(QFileInfo{path}.suffix().toLower()))
          return path;
      }
      return {};
    };
    cell->setDropHandler(
        [file_of](const QMimeData& data) { return !file_of(data).isEmpty(); },
        [file_of, &port, &doc = this->doc](const QMimeData& data) {
      const QString path = file_of(data);
      if(path.isEmpty())
        return;
      CommandDispatcher<>{doc.commandStack}.submit<Process::SetControlValue>(
          port, ossia::value{score::relativizeFilePath(path, doc).toStdString()});
    });
  }

  //! What a display shows for a value: an entry's name, or a number
  static QString displayText(
      const Process::ControlInlet& port, const ossia::value& v,
      const QFontMetricsF& metrics, qreal max_width = 72.)
  {
    if(auto* c = qobject_cast<const Process::ComboBox*>(&port))
    {
      const int i = c->indexOfValue(v);
      if(i >= 0 && i < std::ssize(c->alternatives))
        return c->alternatives[i].first;
    }
    else if(auto* e = qobject_cast<const Process::Enum*>(&port))
    {
      const int i = e->indexOfValue(v);
      if(i >= 0 && i < std::ssize(e->values))
        return e->values[i];
    }
    if(auto str = v.target<std::string>())
    {
      QString text = QString::fromStdString(*str);
      // Files: base name only
      if(text.contains(QLatin1Char('/')) || text.contains(QLatin1Char('\\')))
        text = QFileInfo{text}.completeBaseName();
      else if(text.isEmpty())
        text = QStringLiteral("\u2014");
      return metrics.elidedText(text, Qt::ElideRight, max_width);
    }
    return QString::number(ossia::convert<double>(v), 'g', 4);
  }

  template <typename Item>
  void createDisplay(Item& item, auto... member)
  {
    if constexpr(requires { ((inputs_type{}).*....*member); })
    {
      const int index = avnd::index_in_struct(temp_inputs, member...);
      auto& proc = static_cast<const ProcessModel<Info>&>(this->proc);
      for(auto* p : proc.avnd_input_idx_to_model_ports(index))
      {
        auto* port = qobject_cast<Process::ControlInlet*>(p);
        if(!port)
          continue;
        if(auto* file = qobject_cast<Process::FileChooserBase*>(port))
          acceptFileDrops(*file);
        if constexpr(
            requires { Item::style; } && Item::style == halp::display_style::bar)
        {
          auto* bar = new oscr::ValueBarItem;
          auto show = [bar, port](const ossia::value& v) {
            bar->setValue(oscr::normalizedValue(*port, v));
          };
          show(port->value());
          QObject::connect(port, &Process::ControlInlet::valueChanged, bar, show);
          setupItem(item, *bar);
        }
        else if constexpr(
            requires { Item::style; } && Item::style == halp::display_style::title)
        {
          // No item: shown as the cell's title
          if(auto* cell = enclosingCell())
          {
            auto show = [cell, port, metrics = QFontMetricsF{score::Skin::instance().Medium8Pt}](
                            const ossia::value& v) {
              const auto str = v.target<std::string>();
              cell->setShownTitle(
                  str && !str->empty() ? displayText(*port, v, metrics, 1e6) : QString{});
            };
            show(port->value());
            QObject::connect(port, &Process::ControlInlet::valueChanged, cell, show);
          }
        }
        else
        {
          auto* text
              = new score::SimpleTextItem{score::Skin::instance().Base4.main, nullptr};
          auto show = [text, port, metrics = QFontMetricsF{score::Skin::instance().Medium8Pt}](
                          const ossia::value& v) {
            text->setText(displayText(*port, v, metrics));
          };
          show(port->value());
          QObject::connect(port, &Process::ControlInlet::valueChanged, text, show);
          setupItem(item, *text);
        }
        break;
      }
    }
  }

  void addControlInlet(std::vector<Process::ControlInlet*>& ports, auto... member)
  {
    if constexpr(requires { ((inputs_type{}).*....*member); })
    {
      const int index = avnd::index_in_struct(temp_inputs, member...);
      auto& proc = static_cast<const ProcessModel<Info>&>(this->proc);
      for(auto* p : proc.avnd_input_idx_to_model_ports(index))
      {
        if(auto* port = qobject_cast<Process::ControlInlet*>(p))
        {
          ports.push_back(port);
          return;
        }
      }
    }
    else
    {
      static_assert(sizeof...(member) < 0, "not_a_member_of_inputs");
    }
  }

  template <typename Item>
  void createCustomMultiControl(Item& item, auto... recursive_members)
  {
    std::vector<Process::ControlInlet*> ports;
    std::apply(
        [&](auto... models) { (addControlInlet(ports, recursive_members..., models), ...); },
        Item::models());
    auto* qitem = new oscr::CustomMultiControl<Item&>{item, std::move(ports), *uiEdits};
    if constexpr(requires {
                   Item::selection();
                   item.select = std::function<void(int)>{};
                   item.on_selection_changed(0);
                 })
    {
      auto selection = selectionNamed(Item::selection());
      item.select = [selection](int i) { selection->select(i); };
      selection->listen([guard = QPointer<QObject>{qitem}, &item](int i) {
        if(guard)
          item.on_selection_changed(i);
      });
    }
    setupItem(item, *qitem);
  }

  template <typename Item>
  void createCustom(Item& item)
  {
    static_assert(!requires { item.transaction; });
    if constexpr(requires { item.send_to_timeline = [](halp::timeline_clip) { }; })
    {
      item.send_to_timeline
          = [&proc = this->proc, &doc = this->doc](halp::timeline_clip clip) {
        oscr::sendToTimeline(proc, doc, clip);
      };
    }
    auto* res = new oscr::CustomItem<Item&>{item};
    res->setDocument(this->doc);
    setupItem(item, *res);
    if constexpr(requires { Item::watched(); })
      std::apply([&](auto... m) { (watchControl(item, m), ...); }, Item::watched());
  }

  //! A custom item that shows a control without editing it: its watch() is
  //! given the control's field, with the value the control has, at once and
  //! each time it changes, whether the process runs or not.
  template <typename Item>
  void watchControl(Item& item, auto member)
  {
    using field_type = std::remove_cvref_t<decltype(temp_inputs.*member)>;
    const int index = avnd::index_in_struct(temp_inputs, member);
    auto& proc = static_cast<const ProcessModel<Info>&>(this->proc);
    for(auto* p : proc.avnd_input_idx_to_model_ports(index))
    {
      if(auto* port = qobject_cast<Process::ControlInlet*>(p))
      {
        auto show = [&item, &doc = this->doc](const ossia::value& v) {
          field_type field{};
          SetGUIValue<field_type>{doc}(v, field.value);
          item.watch(field);
        };
        show(port->value());
        QObject::connect(port, &Process::ControlInlet::valueChanged, connections, show);
        return;
      }
    }
  }

  template <typename Item>
  void createCustomControl(Item& item, auto... member)
  {
    if constexpr(requires {
                   item.copy_text = [](std::string) { };
                   item.paste_text = [] { return std::string{}; };
                 })
    {
      item.copy_text = [](std::string text) {
        QGuiApplication::clipboard()->setText(QString::fromStdString(text));
      };
      item.paste_text = [] { return QGuiApplication::clipboard()->text().toStdString(); };
    }
    if constexpr(requires { ((inputs_type{}).*....*member); })
    {
      int index = avnd::index_in_struct(temp_inputs, member...);

      auto& proc = static_cast<const ProcessModel<Info>&>(this->proc);
      auto ports = proc.avnd_input_idx_to_model_ports(index);
      for(auto p : ports)
      {
        if(auto* port = qobject_cast<Process::ControlInlet*>(p))
        {
          auto qitem = new oscr::CustomControl<Item&>{item, *port, this->doc, *uiEdits};
          qitem->setDocument(this->doc);
          Process::ControlLayout lay{.container = qitem};
          QGraphicsItem* root = qitem;
          if(auto* f = portFactory.get(port->concreteKey()))
          {
            if constexpr(requires { Item::show_port_label; })
            {
              auto* column = new score::GraphicsVBoxLayout{this->layout};
              createdLayouts.push_back(column);
              column->setPadding(2.);
              column->setSpacing(2.);
              lay = f->makeLabelItem(*port, this->doc, column, &context);
              qitem->setParentItem(column);
              lay.control = qitem;
              root = column;
            }
            else
              lay.port_item = f->makePortItem(*port, this->doc, this->layout, &context);
          }
          setupControl(this->layout, port, lay, item);
          setupItem(item, *root);
        }
      }
    }
    else if constexpr(requires { ((outputs_type{}).*....*member); })
    {
      int index = avnd::index_in_struct(temp_outputs, member...);

      auto& proc = static_cast<const ProcessModel<Info>&>(this->proc);
      auto ports = proc.avnd_output_idx_to_model_ports(index);
      for(auto p : ports)
      {
        if(auto* port = qobject_cast<Process::ControlOutlet*>(p))
        {
          auto qitem = new oscr::CustomControl<Item&>{item, *port, this->doc, *uiEdits};
          Process::ControlLayout lay{.container = qitem};
          if(auto* f = portFactory.get(port->concreteKey()))
          {
            lay.port_item = f->makePortItem(*port, this->doc, this->layout, &context);
          }
          setupControl(this->layout, port, lay, item);
          setupItem(item, *qitem);
        }
      }
    }
    else
    {
      static_assert(sizeof...(member) < 0, "not_a_member_of_inputs_or_outputs");
    }
  }

  template <typename Item>
  void subLayout(Item& item, score::GraphicsLayout* new_l, auto... recursive_members)
  {
    auto old_l = layout;
    setupLayout(item, *new_l);
    setupItem(item, *new_l);
    layout = new_l;
    createdLayouts.push_back(new_l);

    // A named row of a table starts with its name
    if(auto table = dynamic_cast<score::GraphicsTableLayout*>(old_l))
    {
      if constexpr(requires { Item::name(); })
      {
        makeLabel(Item::name())->setParentItem(new_l);
        table->setRowTitles(true);
      }
      if(auto row = dynamic_cast<score::GraphicsSelectableRow*>(new_l))
      {
        auto it = tableSelections.find(table);
        if(it != tableSelections.end())
        {
          // Index: number of rows before it
          int index = -1;
          for(auto* child : table->childItems())
            if(dynamic_cast<score::GraphicsSelectableRow*>(child))
              ++index;
          auto sel = it->second;
          row->onActivated = [sel, index] { sel->select(index); };
          sel->listen([row, index](int i) { row->setSelected(i == index); });
        }
      }
    }
    if constexpr(avnd::table_layout<Item> && requires { Item::columns(); })
      ++tableDepth;

    if constexpr(requires { Item::condition(); })
      setupCondition<Item>(*new_l, recursive_members...);

    if constexpr(avnd::table_layout<Item>)
    {
      forEachMember(item, [](auto& row) {
        static_assert(
            avnd::hbox_layout<std::remove_cvref_t<decltype(row)>>,
            "The members of a halp table are its rows: structs with "
            "halp_meta(layout, halp::layouts::hbox)");
      });
    }

    // Rows of a table naming a selection select their unit when pressed
    if constexpr(avnd::table_layout<Item> && requires { Item::selection(); })
    {
      auto* table = static_cast<score::GraphicsTableLayout*>(new_l);
      table->setRowsSelectable(true);
      tableSelections[table] = selectionNamed(Item::selection());
    }

    if constexpr(avnd::tab_layout<Item> && requires { Item::selection(); })
    {
      static_assert(!requires { Item::model; },
                    "Tabs use either a UI selection or a control model");
      auto* tabs = static_cast<score::GraphicsTabLayout*>(new_l);
      auto selection = selectionNamed(Item::selection());
      if constexpr(requires {
                     rootUi->bind_selection(Item::selection(), std::function<void(int)>{});
                   })
        rootUi->bind_selection(Item::selection(), [selection](int i) { selection->select(i); });
      selection->listen([guard = QPointer<score::GraphicsTabLayout>{tabs}](int i) {
        if(guard)
          guard->setCurrentIndex(i);
      });
      tabs->onCurrentIndexChanged = [selection](int i) { selection->select(i); };
    }

    if constexpr(avnd::tab_layout<Item> && requires { Item::model; })
    {
      auto* tabs = static_cast<score::GraphicsTabLayout*>(new_l);
      const int index
          = avnd::index_in_struct(temp_inputs, recursive_members..., Item::model);

      // Optional: static constexpr auto when() { return std::array{values...}; }
      // Default: value i shows page i.
      std::vector<int> page_of;
      {
        int page = 0;
        forEachMember(item, [&](auto& p) {
          using page_type = std::remove_cvref_t<decltype(p)>;
          if constexpr(requires { page_type::when(); })
          {
            for(auto v : page_type::when())
            {
              const int i = entryIndex(v);
              if(i < 0)
                continue;
              if(i >= std::ssize(page_of))
                page_of.resize(i + 1, -1);
              page_of[i] = page;
            }
          }
          ++page;
        });
      }
      auto to_page = [page_of](int i) {
        return (i >= 0 && i < std::ssize(page_of) && page_of[i] >= 0) ? page_of[i] : i;
      };
      auto to_value_index = [page_of](int page) {
        for(int i = 0; i < std::ssize(page_of); i++)
          if(page_of[i] == page)
            return i;
        return page;
      };
      // A root tab layout outlives a UI rebuild: its connections go with the build
      auto& model = static_cast<const ProcessModel<Info>&>(this->proc);
      for(auto* base : model.avnd_input_idx_to_model_ports(index))
      {
        if(auto* port = dynamic_cast<Process::Enum*>(base))
        {
          auto select = [tabs, port, to_page](const ossia::value& value) {
            if(const int i = port->indexOfValue(value); i >= 0)
              tabs->setCurrentIndex(to_page(i));
          };
          select(port->value());
          QObject::connect(
              port, &Process::ControlInlet::valueChanged,
              connections ? connections : static_cast<QObject*>(tabs), select);
          if constexpr(!avnd::tag_hide_tabs<Item>)
            tabs->onCurrentIndexChanged
                = [port, to_value_index, &doc = this->doc](int i) {
              const ossia::value value = port->valueAtIndex(to_value_index(i));
              if(value.valid() && port->value() != value)
                CommandDispatcher<>{doc.commandStack}.submit<Process::SetControlValue>(
                    *port, value);
            };
          break;
        }
        if(auto* port = dynamic_cast<Process::ComboBox*>(base))
        {
          auto select = [tabs, port, to_page](const ossia::value& value) {
            if(const int i = port->indexOfValue(value); i >= 0)
              tabs->setCurrentIndex(to_page(i));
          };
          select(port->value());
          QObject::connect(
              port, &Process::ControlInlet::valueChanged,
              connections ? connections : static_cast<QObject*>(tabs), select);
          if constexpr(!avnd::tag_hide_tabs<Item>)
            tabs->onCurrentIndexChanged
                = [port, to_value_index, &doc = this->doc](int i) {
              const ossia::value value = port->valueAtIndex(to_value_index(i));
              if(value.valid() && port->value() != value)
                CommandDispatcher<>{doc.commandStack}.submit<Process::SetControlValue>(
                    *port, value);
            };
          break;
        }
      }
    }

    if constexpr(avnd::strip_detail_layout<Item>)
    {
      auto& strip = *static_cast<score::GraphicsStripDetailLayout*>(new_l);
      createdLayouts.push_back(&strip.strip());
      // Each page: a strip cell with its summary, then the page
      auto page = [&](auto& p) {
        auto* cell = new score::GraphicsStripCell{nullptr};
        using page_type = std::remove_cvref_t<decltype(p)>;
        if constexpr(requires { page_type::name(); })
        {
          const std::string_view name = page_type::name();
          cell->setTitle(QString::fromUtf8(name.data(), qsizetype(name.size())));
        }
        strip.addCell(cell);
        createdLayouts.push_back(cell);
        // A member, so that it lives as long as the UI
        if constexpr(requires { p.summary; })
        {
          layout = cell;
          walkMembers(p.summary, recursive_members..., p.group);
          layout = new_l;
        }
        this->walkLayout(p, recursive_members...);
      };
      forEachMember(item, page);

      // e.g. table rows choose the page
      if constexpr(requires { Item::selection(); })
      {
        auto sel = selectionNamed(Item::selection());
        sel->listen([&strip](int i) { strip.setCurrentIndex(i); });
        strip.onCurrentIndexChanged = [sel](int i) { sel->select(i); };
        if constexpr(avnd::tag_hide_tabs<Item>)
          strip.setStripVisible(false);
      }
    }
    else
    {
      walkMembers(item, recursive_members...);
    }

    if constexpr(avnd::table_layout<Item> && requires { Item::columns(); })
      --tableDepth;
    layout = old_l;
  }

  template <typename Item, typename F>
  static void forEachMember(Item& item, F&& f)
  {
#if AVND_USE_BOOST_PFR
    static constexpr int N = avnd::pfr::tuple_size_v<Item>;
    auto t = avnd::pfr::detail::tie_as_tuple(item);
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      using namespace std;
      using namespace avnd::pfr;
      (f(get<I>(t)), ...);
    }(std::make_index_sequence<N>{});
#else
    auto&& [... members] = item;
    (f(members), ...);
#endif
  }

  template <typename Item>
  void walkMembers(Item& item, auto... recursive_members)
  {
    forEachMember(item, [&](auto& m) { this->walkLayout(m, recursive_members...); });
  }

  template <typename Item>
  auto initRecursiveLayout()
  {
    if constexpr(avnd::hbox_layout<Item>)
    {
      // The rows of a table driving a selection can be selected
      if(auto table = dynamic_cast<score::GraphicsTableLayout*>(this->layout);
         table && tableSelections.contains(table))
      {
        score::GraphicsHBoxLayout* row = new score::GraphicsSelectableRow{this->layout};
        setupRecursiveLayout<Item>(row);
        return row;
      }
    }
    auto new_l = createRecursiveLayout<Item>(this->layout);
    setupRecursiveLayout<Item>(new_l);
    return new_l;
  }

  template <typename Item>
  void walkLayout(Item& item, auto... recursive_members)
  {
    if constexpr(avnd::spacing_layout<Item>)
    {
      auto widg = new score::EmptyRectItem{layout};
      // Static (halp_meta) or per-instance, like halp::spacing{.width, .height}
      double w = 1., h = 1.;
      if constexpr(requires { Item::width(); })
        w = Item::width();
      else if constexpr(requires { item.width; })
        w = item.width;
      if constexpr(requires { Item::height(); })
        h = Item::height();
      else if constexpr(requires { item.height; })
        h = item.height;
      widg->setRect({0, 0, w, h});
      // A spacing that fills its row: static constexpr bool stretch() { return true; }
      if constexpr(requires { Item::stretch(); })
        if(Item::stretch())
          score::setLayoutStretch(*widg);
    }
    else if constexpr(recursive_container_layout<Item>)
    {
      subLayout(item, initRecursiveLayout<Item>(), recursive_members...);
    }
    else if constexpr(avnd::control_layout<Item> && requires { Item::display_only; })
    {
      // Read-only view of a value, e.g. in a strip cell
      createDisplay(item, recursive_members..., item.model);
    }
    else if constexpr(avnd::control_layout<Item>)
    {
      // Widget with some metadata.. FIXME
      // Auto-generated item for a control
      if constexpr(
          sizeof...(recursive_members) > 0
          && !requires { ((inputs_type{}).*....*recursive_members).*item.model; }
          && requires { (inputs_type{}).*item.model; })
      {
        // In a recursive group, a control of the processor itself rather than
        // of the group, e.g. one added after all the groups so as to keep the
        // ids of their ports
        createWidget(item, item.model);
      }
      else
      {
        createWidget(item, recursive_members..., item.model);
      }
    }
    else if constexpr(avnd::custom_multi_control_layout<Item>)
    {
      // Custom-drawn item bound to several controls
      createCustomMultiControl(item, recursive_members...);
    }
    else if constexpr(avnd::custom_control_layout<Item>)
    {
      // Widget with some metadata.. FIXME
      // Custom-drawn item for a control
      createCustomControl(item, recursive_members..., item.model);
    }
    else if constexpr(avnd::custom_layout<Item>)
    {
      // Widget with some metadata.. FIXME
      // This is just a cosmetic item without behaviour or control attached
      createCustom(item);
    }
    else if constexpr(avnd::recursive_group_layout<Item>)
    {
      walkLayout(item.ui, recursive_members..., item.group);
    }
    else if constexpr(avnd::dynamic_controls<Item>)
    {
      walkLayout(item.ui, recursive_members..., item.group);
    }
    else if constexpr(avnd::has_layout<Item>)
    {
      // Treat it like group
      subLayout(item, initRecursiveLayout<Item>(), recursive_members...);
    }
    else
    {
      // Normal widget, e.g. just a const char*
      createWidget(item, item);
    }
  }
};

template <typename Info>
class LayerFactory final : public Process::LayerFactory
{
public:
  virtual ~LayerFactory() { }

private:
  std::optional<double> recommendedHeight() const noexcept override
  {
    if constexpr(requires { (double)Info::layout::height(); })
    {
      return Info::layout::height();
    }
    return Process::LayerFactory::recommendedHeight();
  }

  UuidKey<Process::ProcessModel> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, oscr::ProcessModel<Info>>::get();
  }

  bool matches(const UuidKey<Process::ProcessModel>& p) const override
  {
    return p == Metadata<ConcreteKey_k, oscr::ProcessModel<Info>>::get();
  }

  Process::LayerView* makeLayerView(
      const Process::ProcessModel& proc, const Process::Context& context,
      QGraphicsItem* parent) const final override
  {
    return nullptr;
  }

  Process::LayerPresenter* makeLayerPresenter(
      const Process::ProcessModel& lm, Process::LayerView* v,
      const Process::Context& context, QObject* parent) const final override
  {
    return nullptr;
  }

  template <typename Item>
  static void init_bus(ProcessModel<Info>& proc, Item& item)
  {
    auto ptr = &item;
    if constexpr(avnd::has_gui_to_processor_bus<Info>)
    {
      // ui -> engine
      ptr->bus.send_message = MessageBusSender{proc.from_ui};
    }

    if constexpr(avnd::has_processor_to_gui_bus<Info>)
    {
      // engine -> ui: every view of the process listens.
      proc.add_to_ui_listener(ptr, [ptr = QPointer{ptr}](QByteArray mess) {
        // FIXME this is not enough as the message may be sent from another thread?
        if(!ptr)
          return;
        // What the processor tells the ui does not edit the document
        UiEdits::Reacting r{ptr->uiEdits};

        if constexpr(requires { ptr->bus.process_message(); })
        {
          ptr->bus.process_message();
        }
        else if constexpr(requires { ptr->bus.process_message(ptr->ui); })
        {
          ptr->bus.process_message(ptr->ui);
        }
        else if constexpr(requires { ptr->bus.process_message(ptr->ui, {}); })
        {
          std::decay_t<avnd::second_argument<&Info::ui::bus::process_message>> arg;
          MessageBusReader b{mess};
          b(arg);
          ptr->bus.process_message(ptr->ui, std::move(arg));
        }
        else
        {
          ptr->bus.process_message(ptr->ui, {});
        }
      });
    }

    if_possible(ptr->bus.init(ptr->ui));
  }

  auto makeItemImpl(ProcessModel<Info>& proc, QGraphicsItem* parent) const noexcept
  {
    using ui_type = typename Info::ui;
    using root_layout_type
        = std::remove_cvref_t<decltype(*createRecursiveLayout<ui_type>(nullptr))>;

    auto new_l = new RootItem<Info, root_layout_type>{parent};
    setupRecursiveLayout<ui_type>(new_l);
    if constexpr(requires { sizeof(typename Info::ui::bus); })
      init_bus(proc, *new_l);

    if constexpr(requires { new_l->ui.start(); })
    {
      QObject::connect(&proc, &Process::ProcessModel::startExecution, new_l, [new_l] {
        UiEdits::Reacting r{new_l->uiEdits};
        new_l->ui.start();
      });
    }
    if constexpr(requires { new_l->ui.stop(); })
    {
      QObject::connect(&proc, &Process::ProcessModel::stopExecution, new_l, [new_l] {
        UiEdits::Reacting r{new_l->uiEdits};
        new_l->ui.stop();
      });
    }
    if constexpr(requires { new_l->ui.reset(); })
    {
      QObject::connect(&proc, &Process::ProcessModel::resetExecution, new_l, [new_l] {
        UiEdits::Reacting r{new_l->uiEdits};
        new_l->ui.reset();
      });
    }
    return new_l;
  }

  score::ResizeableItem* makeItem(
      const Process::ProcessModel& proc, const Process::Context& ctx,
      QGraphicsItem* parent) const final override
  {
    using namespace score;
    auto& process = static_cast<const ProcessModel<Info>&>(proc);

    auto rootItem = makeItemImpl(const_cast<ProcessModel<Info>&>(process), parent);
    rootItem->uiEdits = new UiEdits{ctx, rootItem};

    auto recreate = [parent, &proc, &ctx, rootItem] {
      delete rootItem->uiConnections;
      rootItem->uiConnections = new QObject{rootItem};
      LayoutBuilder<Info> b{
          *rootItem,     proc,
          ctx,           ctx.app.interfaces<Process::PortFactoryList>(),
          proc.inlets(), proc.outlets(),
      };
      b.rootUi = &rootItem->ui;
      b.connections = rootItem->uiConnections;
      b.uiEdits = rootItem->uiEdits;
      b.layout = parent;
      // avnd UIs declare their own spacing
      b.marginOnNestedLayouts = false;

      b.subLayout(rootItem->ui, rootItem);

      b.finalizeLayout(rootItem);

      rootItem->fitChildrenRect();

      {
        UiEdits::Reacting r{rootItem->uiEdits};
        if_possible(b.rootUi->on_control_update());
      }
    };

    // Delete the connections before the widgets: a widget losing focus while
    // being deleted still emits its edit.
    auto rebuild = [rootItem, recreate] {
      delete rootItem->uiConnections;
      rootItem->uiConnections = nullptr;
      auto cld = rootItem->childItems();
      for(auto item : cld)
      {
        delete item;
      }
      recreate();
    };
    QObject::connect(&proc, &Process::ProcessModel::inletsChanged, rootItem, rebuild);
    QObject::connect(&proc, &Process::ProcessModel::outletsChanged, rootItem, rebuild);

    recreate();
    return rootItem;
  }
};

}
