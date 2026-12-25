#pragma once
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessFlags.hpp>
#include <Process/ProcessMetadata.hpp>

#include <Dataflow/CurveInlet.hpp>
#include <Engine/Node/CommonWidgets.hpp>

#include <score/plugins/UuidKey.hpp>

#include <ossia/dataflow/audio_port.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/dataflow/safe_nodes/tick_policies.hpp>

#include <boost/container/vector.hpp>

#include <avnd/binding/ossia/dynamic_ports.hpp>
#include <avnd/binding/ossia/qt.hpp>
#include <avnd/binding/ossia/time_controls.hpp>
#include <avnd/binding/ossia/to_value.hpp>
#include <avnd/binding/ossia/uuid.hpp>
#include <avnd/common/concepts_polyfill.hpp>
#include <avnd/common/struct_reflection.hpp>
#include <avnd/concepts/audio_port.hpp>
#include <avnd/concepts/channels.hpp>
#include <avnd/concepts/curve.hpp>
#include <avnd/concepts/folder_items.hpp>
#include <avnd/concepts/gfx.hpp>
#include <avnd/concepts/midi_port.hpp>
#include <avnd/concepts/parameter.hpp>
#include <avnd/introspection/input.hpp>
#include <avnd/wrappers/metadatas.hpp>
#include <avnd/wrappers/widgets.hpp>

#include <cmath>

#include <span>
#include <type_traits>

#define make_uuid(text) score::uuids::string_generator::compute((text))

namespace oscr
{
//! Whether the process model has to keep an instance of the object around, to
//! run the callbacks that are declared on its ports: the controllers that
//! resize the dynamic ports, and the on_controller_setup / on_controller_interaction
//! hooks, which are also used by objects without dynamic ports.
template <typename T>
concept has_ports_callbacks
    = oscr::has_controller_ports<T> || oscr::has_dynamic_ports<T>
      || (avnd::controller_setup_port_input_introspection<T>::size > 0);

template <typename Node, typename FieldIndex>
struct CustomFloatControl;

template <typename BaseInletType, typename Node, typename T, typename FieldIndex>
struct CustomGenericControl;
}

template <typename Node, typename FieldIndex>
struct is_custom_serialized<oscr::CustomFloatControl<Node, FieldIndex>> : std::true_type
{
};

template <typename BaseInletType, typename Node, typename T, typename FieldIndex>
struct is_custom_serialized<
    oscr::CustomGenericControl<BaseInletType, Node, T, FieldIndex>> : std::true_type
{
};

namespace oscr
{

struct CustomFloatControlBase : public Process::ControlInlet
{
  using Process::ControlInlet::ControlInlet;

  CustomFloatControlBase(
      float min, float max, float init, const QString& name, Id<Process::Port> id,
      QObject* parent)
      : ControlInlet{name, id, parent}
  {
    displayHandledExplicitly = true;
    setValue(init);
    setInit(init);
    setDomain(ossia::make_domain(min, max));
  }

  auto getMin() const noexcept { return domain().get().template convert_min<float>(); }
  auto getMax() const noexcept { return domain().get().template convert_max<float>(); }

  void setupExecution(ossia::inlet& inl, QObject* exec_context) const noexcept override
  {
    auto& port = **safe_cast<ossia::value_inlet*>(&inl);
    port.type = ossia::val_type::FLOAT;
    port.domain = domain().get();
  }
};

template <typename Node, typename FieldIndex>
struct CustomFloatControl : public CustomFloatControlBase
{
  using CustomFloatControlBase::CustomFloatControlBase;

  static key_type static_concreteKey() noexcept
  {
    return make_field_uuid<Node>(true, FieldIndex{});
  }
  key_type concreteKey() const noexcept override { return static_concreteKey(); }

  void serialize_impl(const VisitorVariant& vis) const noexcept override
  {
    score::serialize_dyn(vis, *this);
  }

  ~CustomFloatControl() = default;
};

template <typename BaseInletType, typename Node, typename T, typename FieldIndex>
struct CustomGenericControl : public BaseInletType
{
  using BaseInletType::BaseInletType;
  void setValue(const ossia::value& value) override
  {
    if constexpr(requires { T::migrate_value(value); })
      BaseInletType::setValue(T::migrate_value(value));
    else
      BaseInletType::setValue(value);
  }

  static BaseInletType::key_type static_concreteKey() noexcept
  {
    return make_field_uuid<Node>(true, FieldIndex{});
  }
  BaseInletType::key_type concreteKey() const noexcept override
  {
    return static_concreteKey();
  }

  void serialize_impl(const VisitorVariant& vis) const noexcept override
  {
    score::serialize_dyn(vis, *this);
  }

  ~CustomGenericControl() = default;
};

template <typename BaseInletType, typename Node, typename T, typename FieldIndex>
using ControlTypeToUse = std::conditional_t<
    avnd::controller_interaction_port<T>,
    CustomGenericControl<BaseInletType, Node, T, FieldIndex>, BaseInletType>;
}
template <typename Node, typename FieldIndex>
struct TSerializer<DataStream, oscr::CustomFloatControl<Node, FieldIndex>>
{
  using model_type = oscr::CustomFloatControl<Node, FieldIndex>;
  static void readFrom(DataStream::Serializer& s, const model_type& p)
  {
    s.read((const Process::ControlInlet&)p);
  }

  static void writeTo(DataStream::Deserializer& s, model_type& eff) { }
};

template <typename Node, typename FieldIndex>
struct TSerializer<JSONObject, oscr::CustomFloatControl<Node, FieldIndex>>
{
  using model_type = oscr::CustomFloatControl<Node, FieldIndex>;
  static void readFrom(JSONObject::Serializer& s, const model_type& p)
  {
    s.read((const Process::ControlInlet&)p);
  }

  static void writeTo(JSONObject::Deserializer& s, model_type& eff) { }
};

template <typename BaseInletType, typename Node, typename T, typename FieldIndex>
struct TSerializer<
    DataStream, oscr::CustomGenericControl<BaseInletType, Node, T, FieldIndex>>
{
  using model_type = oscr::CustomGenericControl<BaseInletType, Node, T, FieldIndex>;
  static void readFrom(DataStream::Serializer& s, const model_type& p)
  {
    s.read((const BaseInletType&)p);
  }

  static void writeTo(DataStream::Deserializer& s, model_type& eff) { }
};

template <typename BaseInletType, typename Node, typename T, typename FieldIndex>
struct TSerializer<
    JSONObject, oscr::CustomGenericControl<BaseInletType, Node, T, FieldIndex>>
{
  using model_type = oscr::CustomGenericControl<BaseInletType, Node, T, FieldIndex>;
  static void readFrom(JSONObject::Serializer& s, const model_type& p)
  {
    s.read((const BaseInletType&)p);
  }

  static void writeTo(JSONObject::Deserializer& s, model_type& eff) { }
};

namespace oscr
{

struct xy_bounds
{
  ossia::vec2f min, max, init;
};

//! The bounds of an xy control from its range: one for both axes, one for both
//! axes with a point to start from, or one per axis
template <typename T>
static constexpr xy_bounds xyBounds() noexcept
{
  constexpr auto c = avnd::get_range<T>();
  if constexpr(requires {
                 c.min == 0.f;
                 c.max == 0.f;
                 c.init == 0.f;
               })
  {
    return {
        {float(c.min), float(c.min)},
        {float(c.max), float(c.max)},
        {float(c.init), float(c.init)}};
  }
  else if constexpr(requires {
                      c.min == 0.f;
                      c.max == 0.f;
                    })
  {
    auto [ix, iy] = c.init;
    return {{float(c.min), float(c.min)}, {float(c.max), float(c.max)}, {float(ix), float(iy)}};
  }
  else
  {
    auto [mx, my] = c.min;
    auto [Mx, My] = c.max;
    auto [ix, iy] = c.init;
    return {{float(mx), float(my)}, {float(Mx), float(My)}, {float(ix), float(iy)}};
  }
}

template <typename Node, typename T, std::size_t N>
static inline auto
make_control_in(avnd::field_index<N>, Id<Process::Port>&& id, QObject* parent)
{
  using value_type = as_type(T::value);
  constexpr auto name = avnd::get_name<T>();
  QString qname = QString::fromUtf8(name.data(), name.size());

  constexpr auto widg = avnd::get_widget<T>();

  // FIXME log normalization & friends

  if constexpr(avnd::curve_port<T>)
  {
    return new Dataflow::CurveInlet(id, parent);
  }
  else if constexpr(widg.widget == avnd::widget_type::bang)
  {
    return new Process::ImpulseButton{qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::button)
  {
    return new Process::Button{qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::toggle)
  {
    static constexpr auto c = avnd::get_range<T>();
    if constexpr(requires { c.values(); })
    {
      return new Process::ChooserToggle{
          {c.values[0], c.values[1]}, c.init, qname, id, parent};
    }
    else
    {
      return new Process::Toggle{bool(c.init), qname, id, parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::slider)
  {
    static constexpr auto c = avnd::get_range<T>();
    if constexpr(std::is_integral_v<value_type>)
    {
      return new Process::IntSlider{c.min, c.max, c.init, qname, id, parent};
    }
    else
    {
      if constexpr(avnd::has_mapper<T>)
      {
        return new CustomFloatControl<Node, avnd::field_index<N>>{c.min, c.max, c.init,
                                                                  qname, id,    parent};
      }
      else
      {
        return new Process::FloatSlider{c.min, c.max, c.init, qname, id, parent};
      }
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::log_slider)
  {
    static constexpr auto c = avnd::get_range<T>();
    return new Process::LogFloatSlider{c.min, c.max, c.init, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::log_knob)
  {
    // FIXME
    static constexpr auto c = avnd::get_range<T>();
    return new Process::LogFloatSlider{c.min, c.max, c.init, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::time_chooser)
  {
    static constexpr auto c = avnd::get_range<T>();
    auto tc = new Process::TimeChooser{c.min, c.max, c.init, qname, id, parent};
    // A synced value whose mode is 1 restarts at the bar lines, as every one
    // saved before the choice existed did: an object that wants one pulse
    // across them starts its new controls as a pulse, its init a note value.
    if constexpr(oscr::starts_as_pulse<T>)
    {
      const ossia::vec2f pulse{c.init, float(Process::TimeChooser::SyncedPulse)};
      tc->setValue(pulse);
      tc->setInit(pulse);
    }
    return tc;
  }
  else if constexpr(widg.widget == avnd::widget_type::grid_chooser)
  {
    // halp::grid_chooser declares grid() and period_name(); a hand-written
    // grid control gets the defaults of halp::grid_setup.
    uint32_t units = 1u | 2u | 4u;
    int max_bars = 16;
    double max_seconds = 8.;
    if constexpr(requires { T::grid(); })
    {
      static constexpr auto g = T::grid();
      units = g.units;
      max_bars = g.max_bars;
      if constexpr(requires { g.max_seconds; })
        max_seconds = g.max_seconds;
    }
    QString period = QStringLiteral("loop");
    if constexpr(requires { T::period_name(); })
    {
      static constexpr std::string_view p = T::period_name();
      period = QString::fromUtf8(p.data(), qsizetype(p.size()));
    }
    const auto init = T{}.value;
    return new Process::GridChooser{
        ossia::vec2f{float(init.value), float(int(init.unit))},
        units,
        max_bars,
        max_seconds,
        std::move(period),
        qname,
        id,
        parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::folder)
  {
    if constexpr(avnd::has_range<T>) {
      static constexpr auto c = avnd::get_range<T>();
#if defined(_MSC_VER)
      auto init = std::begin(c.init);
      if constexpr(std::is_same_v<std::decay_t<decltype(init)>, const char*>)
        return new Process::FolderChooser{QString::fromUtf8(init, std::size(c.init)), qname, id, parent};
      else
        return new Process::FolderChooser{QString::fromUtf8(c.init.data(), c.init.size()), qname, id, parent};
#else
      return new Process::FolderChooser{
          QString::fromUtf8(&*std::begin(c.init), std::size(c.init)), qname, id, parent};
#endif
    } else {
      return new Process::FolderChooser{"", qname, id, parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::file)
  {
    QString filters;
    if constexpr(requires { T::filters(); })
    {
      constexpr std::string_view f = T::filters();
      filters = QString::fromUtf8(f.data(), f.size());
    }
    return new Process::FileChooser{"", filters, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::range_slider)
  {
    static constexpr auto c = avnd::get_range<T>();
    // The bounds' type: the value is a {start, end} pair
    if constexpr(std::is_integral_v<std::decay_t<decltype(value_type{}.start)>>)
    {
      auto [start, end] = c.init;
      return new Process::IntRangeSlider{(int)c.min, (int)c.max, {(float)start, (float)end},
                                         qname, id,    parent};
    }
    else
    {
      auto [start, end] = c.init;
      return new Process::FloatRangeSlider{c.min, c.max, {(float)start, (float)end},
                                           qname, id,    parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::range_spinbox)
  {
    static constexpr auto c = avnd::get_range<T>();
    // The bounds' type: the value is a {start, end} pair
    if constexpr(std::is_integral_v<std::decay_t<decltype(value_type{}.start)>>)
    {
      auto [start, end] = c.init;
      return new Process::IntRangeSpinBox{(int)c.min, (int)c.max, {(float)start, (float)end},
                                          qname, id,    parent};
    }
    else
    {
      auto [start, end] = c.init;
      return new Process::FloatRangeSpinBox{c.min, c.max, {(float)start, (float)end},
                                            qname, id,    parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::string_list)
  {
    auto p
        = new CustomGenericControl<Process::MultiSlider, Node, T, avnd::field_index<N>>{
            oscr::to_ossia_value(T{}.value), qname, id, parent};
    p->setDomain(State::Domain{});
    return p;
  }
  else if constexpr(
      widg.widget == avnd::widget_type::value_list
      || widg.widget == avnd::widget_type::note_matrix
      || widg.widget == avnd::widget_type::channel_mask
      || widg.widget == avnd::widget_type::toggle_grid)
  {
    // An empty domain: the port must not clamp the list
    auto p
        = new CustomGenericControl<Process::MultiSlider, Node, T, avnd::field_index<N>>{
            oscr::to_ossia_value(T{}.value), qname, id, parent};
    p->setDomain(State::Domain{});
    return p;
  }
  else if constexpr(widg.widget == avnd::widget_type::multi_slider)
  {
    std::vector<ossia::value> init;
    if constexpr(requires(const T& t) { std::begin(t.value), std::end(t.value); })
    {
      const T t{};
      init.assign(std::begin(t.value), std::end(t.value));
    }
    return new Process::MultiSlider{init, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::multi_slider_xy)
  {
    std::vector<ossia::value> init;
    return new Process::MultiSliderXY{init, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::path_generator_xy)
  {
    std::vector<ossia::value> init;
    return new Process::PathGeneratorXY{init, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::spinbox)
  {
    static constexpr auto c = avnd::get_range<T>();
    if constexpr(std::is_integral_v<value_type>)
    {
      return new ControlTypeToUse<Process::IntSpinBox, Node, T, avnd::field_index<N>>{
          c.min, c.max, c.init, qname, id, parent};
    }
    else
    {
      return new Process::FloatSpinBox{c.min, c.max, c.init, qname, id, parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::knob)
  {
    static constexpr auto c = avnd::get_range<T>();
    if constexpr(std::is_integral_v<value_type>)
    {
      // FIXME do a IntKnob
      return new Process::IntSlider{c.min, c.max, c.init, qname, id, parent};
    }
    else
    {
      if constexpr(avnd::has_mapper<T>)
      {
        return new CustomFloatControl<Node, avnd::field_index<N>>{c.min, c.max, c.init,
                                                                  qname, id,    parent};
      }
      else
      {
        return new Process::FloatKnob{c.min, c.max, c.init, qname, id, parent};
      }
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::lineedit)
  {
    if constexpr(avnd::has_range<T>)
    {
      static constexpr auto c = avnd::get_range<T>();
      if constexpr(avnd::program_parameter<T>)
      {
        auto p = new Process::ProgramEdit{c.init.data(), qname, id, parent};
        p->language = T::language();
        return p;
      }
      else
        return new ControlTypeToUse<Process::LineEdit, Node, T, avnd::field_index<N>>{
            c.init.data(), qname, id, parent};
    }
    else
    {
      if constexpr(avnd::program_parameter<T>)
      {
        auto p = new Process::ProgramEdit{"", qname, id, parent};
        p->language = T::language();
        return p;
      }
      else
        return new ControlTypeToUse<Process::LineEdit, Node, T, avnd::field_index<N>>{
            "", qname, id, parent};
    }
  }
  else if constexpr(avnd::folder_items_parameter<T>)
  {
    // Folder-backed, string-valued combobox: the value IS the selected file
    // name, so an object uses it directly like a file-name string. Items are
    // filled from the sibling folder port at edit time by the model.
    static constexpr auto c = avnd::get_range<T>();
    const std::string initv{c.init};
    std::vector<std::pair<QString, ossia::value>> initAlts;
    initAlts.emplace_back(QString::fromStdString(initv), initv);
    auto combo = new Process::ComboBox{
        std::move(initAlts), ossia::value{initv}, qname, id, parent};
    combo->folderPortName
        = QString::fromUtf8(T::folder_port().data(), T::folder_port().size());
    // extensions(): space-separated suffixes ("wav aif json") -> "*.wav" ...
    const std::string_view ex = T::extensions();
    std::size_t pos = 0;
    while(pos < ex.size())
    {
      auto sp = ex.find(' ', pos);
      if(sp == std::string_view::npos)
        sp = ex.size();
      if(sp > pos)
      {
        auto suffix = QString::fromUtf8(ex.data() + pos, int(sp - pos));
        // Both "wav" and ".wav" are natural to write; normalise so neither
        // turns into the glob "*..wav", which matches nothing.
        while(suffix.startsWith('.'))
          suffix.remove(0, 1);
        if(!suffix.isEmpty())
          combo->fileExtensions.push_back("*." + suffix);
      }
      pos = sp + 1;
    }
    return combo;
  }
  else if constexpr(widg.widget == avnd::widget_type::combobox)
  {
    static constexpr auto c = avnd::get_range<T>();
    using init_type = std::decay_t<decltype(c.init)>;
    ossia::value init;
    if constexpr(std::is_integral_v<init_type> || std::is_enum_v<init_type>)
      init = static_cast<int>(c.init);
    else
      init = c.init;
    return new Process::ComboBox{
        to_combobox_range(c.values), std::move(init), qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::choices)
  {
    static constexpr auto c = avnd::get_range<T>();
    auto enums = avnd::to_enum_range(c.values);
    static_assert(
        std::is_integral_v<decltype(c.init)> || std::is_enum_v<decltype(c.init)>);
    auto init = enums[static_cast<int>(c.init)];
    std::vector<QString> pixmaps;
    if constexpr(avnd::has_pixmaps<T>)
    {
      for(std::string_view pix : avnd::get_pixmaps<T>())
      {
        pixmaps.push_back(QString::fromLatin1(pix.data(), pix.size()));
      }
    }
    return new Process::Enum{
        std::move(enums), pixmaps, std::move(init), qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::xy)
  {
    static constexpr auto b = xyBounds<T>();
    return new Process::XYSlider{b.min, b.max, b.init, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::xyz)
  {
    static constexpr auto c = avnd::get_range<T>();
    if constexpr(requires {
                   c.min == 0.f;
                   c.max == 0.f;
                   c.init == 0.f;
                 })
    {
      return new Process::XYZSlider{
          {c.min, c.min, c.min},
          {c.max, c.max, c.max},
          {c.init, c.init, c.init},
          qname,
          id,
          parent};
    }
    else
    {
      auto [mx, my, mz] = c.min;
      auto [Mx, My, Mz] = c.max;
      auto [ix, iy, iz] = c.init;
      return new Process::XYZSlider{{mx, my, mz}, {Mx, My, Mz}, {ix, iy, iz},
                                    qname,        id,           parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::xy_spinbox)
  {
    using data_type = std::decay_t<decltype(value_type{}.x)>;
    static constexpr auto b = xyBounds<T>();
    // As for xyz_spinbox: the port may set another default in its constructor
    auto init = b.init;
    if constexpr(std::is_default_constructible_v<T>)
    {
      const auto [ix, iy] = T{}.value;
      init = {float(ix), float(iy)};
    }
    return new Process::XYSpinboxes{
        b.min, b.max, init, std::is_integral_v<data_type>, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::xyz_spinbox)
  {
    static constexpr auto c = avnd::get_range<T>();
    if constexpr(requires {
                   c.min == 0.f;
                   c.max == 0.f;
                   c.init == 0.f;
                 })
    {
      // halp::range only has a scalar init: a port that needs another
      // default per axis sets it in its constructor.
      std::array<float, 3> init{c.init, c.init, c.init};
      if constexpr(std::is_default_constructible_v<T>)
      {
        const auto [ix, iy, iz] = T{}.value;
        init = {float(ix), float(iy), float(iz)};
      }
      return new Process::XYZSpinboxes{
          {c.min, c.min, c.min},
          {c.max, c.max, c.max},
          {init[0], init[1], init[2]},
          false,
          qname,
          id,
          parent};
    }
    else
    {
      auto [mx, my, mz] = c.min;
      auto [Mx, My, Mz] = c.max;
      auto [ix, iy, iz] = c.init;
      return new Process::XYZSpinboxes{{mx, my, mz}, {Mx, My, Mz}, {ix, iy, iz},
                                       false,        qname,        id,           parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::xyzw_spinbox)
  {
    static constexpr auto c = avnd::get_range<T>();
    if constexpr(requires {
                   c.min == 0.f;
                   c.max == 0.f;
                   c.init == 0.f;
                 })
    {
      std::array<float, 3> init{c.init, c.init, c.init};
      if constexpr(std::is_default_constructible_v<T>)
      {
        const auto [ix, iy, iz, iw] = T{}.value;
        init = {float(ix), float(iy), float(iz)};
      }
      return new Process::XYZSpinboxes{
          {c.min, c.min, c.min},
          {c.max, c.max, c.max},
          {init[0], init[1], init[2]},
          false,
          qname,
          id,
          parent};
    }
    else
    {
      auto [mx, my, mz, mw] = c.min;
      auto [Mx, My, Mz, Mw] = c.max;
      auto [ix, iy, iz, iw] = c.init;
      // FIXME we don't have a good 4-way widget
      return new Process::XYZSpinboxes{{mx, my, mz}, {Mx, My, Mz}, {ix, iy, iz},
                                       false,        qname,        id,           parent};
    }
  }
  else if constexpr(widg.widget == avnd::widget_type::color)
  {
    static constexpr auto c = avnd::get_range<T>();
    static constexpr auto i = c.init;
    return new Process::HSVSlider{{i.r, i.g, i.b, i.a}, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::control)
  {
    return new Process::ControlInlet{qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::no_control)
  {
    return new Process::ValueInlet{qname, id, parent};
  }
  else
  {
    static_assert(T::is_not_a_valid_control);
  }
}

template <typename T, std::size_t N>
static inline auto
make_control_out(avnd::field_index<N>, Id<Process::Port>&& id, QObject* parent)
{
  constexpr auto name = avnd::get_name<T>();
  constexpr auto widg = avnd::get_widget<T>();
  QString qname = QString::fromUtf8(name.data(), name.size());

  // FIXME log normalization & friends

  if constexpr(widg.widget == avnd::widget_type::bargraph)
  {
    static constexpr auto c = avnd::get_range<T>();
    return new Process::Bargraph{c.min, c.max, c.init, qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::control)
  {
    return new Process::ControlOutlet{qname, id, parent};
  }
  else if constexpr(widg.widget == avnd::widget_type::no_control)
  {
    return new Process::ValueOutlet{qname, id, parent};
  }
  else if constexpr(avnd::fp_ish<decltype(T::value)>)
  {
    static constexpr auto c = avnd::get_range<T>();
    return new Process::Bargraph{c.min, c.max, c.init, qname, id, parent};
  }
  else
  {
    return new Process::ControlOutlet{qname, id, parent};
  }
}

template <typename T>
static inline constexpr auto make_control_out(const T& t)
{
  return make_control_out<T>();
}
}
