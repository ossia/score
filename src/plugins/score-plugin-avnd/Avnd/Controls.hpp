#pragma once
#include <score/model/Skin.hpp>
#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/StringListEditor.hpp>

#include <halp/value_list.hpp>
#include <halp/toggle_grid.hpp>

#include <Scenario/Commands/SetControllerControlValue.hpp>

#include <Crousti/Executor.hpp>
#include <Crousti/Layer.hpp>
#include <Crousti/ProcessModel.hpp>
#include <Crousti/ScoreLayer.hpp>
#include <Dataflow/WidgetInletFactory.hpp>

#include <score/graphics/DefaultGraphicsKnobImpl.hpp>
#include <score/graphics/DefaultGraphicsSliderImpl.hpp>
#include <score/graphics/GraphicsSliderBaseImpl.hpp>
#include <score/graphics/WidgetPresentation.hpp>
#include <score/graphics/widgets/QGraphicsRangeSlider.hpp>
#include <score/graphics/widgets/QGraphicsSlider.hpp>

#include <ossia/detail/for_each.hpp>

#include <boost/mp11/algorithm.hpp>

#include <QGraphicsProxyWidget>
#include <QPointer>

namespace oscr
{

template <typename N>
using reflect_mapped_controls =
    typename avnd::mapped_control_input_introspection<N>::field_reflections_type;

template <typename Field>
struct NormalizerFromMapper
{
  static inline constexpr auto mapper = avnd::get_mapper<Field>();
  static float map(float val) noexcept { return mapper.map(val); }
  static float unmap(float val) noexcept { return mapper.unmap(val); }

  template <typename T>
  static float to01(const T& slider, float val) noexcept
  {
    const auto min = slider.getMin();
    const auto max = slider.getMax();

    // [a; b] -> [0; 1] in linear space
    const auto in_01 = (val - min) / (max - min);

    // [0; 1] -> [0; 1] in e.g. log space
    return map(in_01);
  }

  template <typename T>
  static float from01(const T& slider, float in_01) noexcept
  {
    const auto min = slider.getMin();
    const auto max = slider.getMax();

    // [0; 1] in e.g. log space -> [0; 1] in linear space
    const auto unmapped = unmap(in_01);

    // [0; 1] in linear space -> [a; b]
    return min + unmapped * (max - min);
  }
};

template <typename Field>
class CustomTextGraphicsSlider final : public score::QGraphicsSlider
{
public:
  using score::QGraphicsSlider::QGraphicsSlider;

  double getMin() const noexcept { return this->min; }
  double getMax() const noexcept { return this->max; }
  double unmap(double v) const noexcept
  {
    return NormalizerFromMapper<Field>::to01(*this, v);
  }
  double map(double v) const noexcept
  {
    return NormalizerFromMapper<Field>::from01(*this, v);
  }

private:
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override
  {
    const double number
        = map(score::shownNumber(*this, m_value, m_execValue, m_hasExec, m_grab));
    score::DefaultGraphicsSliderImpl::paint(
        *this, score::Skin::instance(), QString::number(number, 'f', 3), painter, widget,
        option);
  }

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsSliderImpl::mousePressEvent(*this, event);
  }

  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsSliderImpl::mouseMoveEvent(*this, event);
  }

  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsSliderImpl::mouseReleaseEvent(*this, event);
  }

  // Must be overridden so that the reset to init goes through our mapped unmap()
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsSliderImpl::mouseDoubleClickEvent(*this, event);
  }

  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override
  {
    event->accept();
  }
};

template <typename Field>
class CustomTextGraphicsKnob final : public score::QGraphicsKnob
{
public:
  using score::QGraphicsKnob::QGraphicsKnob;

  double getMin() const noexcept { return this->min; }
  double getMax() const noexcept { return this->max; }
  double unmap(double v) const noexcept
  {
    return NormalizerFromMapper<Field>::to01(*this, v);
  }
  double map(double v) const noexcept
  {
    return NormalizerFromMapper<Field>::from01(*this, v);
  }

private:
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override
  {
    const double val
        = map(score::shownNumber(*this, m_value, m_execValue, m_hasExec, m_grab));
    const double abs = std::abs(val);
    int pres = abs < 10. ? 3 : abs < 100. ? 2 : abs < 1000. ? 1 : 0;
    score::DefaultGraphicsKnobImpl::paint(
        *this, score::Skin::instance(), QString::number(val, 'f', pres), painter,
        widget, option);
  }

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsKnobImpl::mousePressEvent(*this, event);
  }

  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsKnobImpl::mouseMoveEvent(*this, event);
  }

  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsKnobImpl::mouseReleaseEvent(*this, event);
  }

  // Must be overridden so that the reset to init goes through our mapped unmap()
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override
  {
    score::DefaultGraphicsKnobImpl::mouseDoubleClickEvent(*this, event);
  }

  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override
  {
    event->accept();
  }
};

template <typename Field>
struct MatchingWidget
{
  using type = CustomTextGraphicsSlider<Field>;
};
template <typename Field>
  requires requires { Field::widget::knob; }
struct MatchingWidget<Field>
{
  using type = CustomTextGraphicsKnob<Field>;
};

template <typename Field>
concept string_list_field = requires { Field::widget::string_list; };

template <typename Field>
concept value_list_field = requires { Field::widget::value_list; };

template <typename Field>
concept note_matrix_field = requires { Field::widget::note_matrix; };

template <typename Field>
concept channel_mask_field = requires { Field::widget::channel_mask; };

template <typename Field>
concept toggle_grid_field = requires { Field::widget::toggle_grid; };

template <typename Node, typename Refl>
struct CustomControlFactory;

template <typename Node, std::size_t N, typename Field>
  requires(
      !avnd::controller_interaction_port<Field> && !string_list_field<Field>
      && !value_list_field<Field> && !note_matrix_field<Field>
      && !channel_mask_field<Field> && !toggle_grid_field<Field>)
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          oscr::CustomFloatControl<Node, avnd::field_index<N>>,
          WidgetFactory::FloatControl<
              typename MatchingWidget<Field>::type, NormalizerFromMapper<Field>, true>>
{
};

//! The controller fields for which make_control_in (Concepts.hpp) makes a
//! CustomGenericControl, and which thus need the matching port factory. Any
//! other control with an on_controller_interaction hook -- a toggle, a float
//! slider, a control without a widget -- is a plain control: it has nothing
//! to register, and instantiating a factory for it must not be attempted.
template <typename Field>
concept controller_spinbox_field
    = avnd::controller_interaction_port<Field> && avnd::has_widget<Field>
      && std::is_integral_v<as_type(Field::value)>
      && (avnd::get_widget<Field>().widget == avnd::widget_type::spinbox);

template <typename Field>
concept controller_lineedit_field
    = avnd::controller_interaction_port<Field> && avnd::has_widget<Field>
      && avnd::string_parameter<Field> && !avnd::program_parameter<Field>
      && (avnd::get_widget<Field>().widget == avnd::widget_type::lineedit);

//! Controls with an on_controller_interaction hook: editing one changes the
//! ports of its process.
//!
//! The command is not submitted from inside the widget's own signal: the
//! resize rebuilds the process's UI (DefaultEffectItem::reset, the port
//! inspector...), that is, the very widget delivering the edit. Tearing it
//! down mid-delivery is a use-after-free in the inspector, and in the graphics
//! scene hiding the grabber re-emits the edit through QEvent::UngrabMouse
//! before the first one is done, nesting a second redo() inside the first.
//! So the command is posted, to run once the event is over. The inlet is the
//! context: it lives in the main thread and going away cancels the post.
//! A post that finds the value unchanged does nothing: the release of a
//! spinbox emits the edit whether or not the value moved.
template <typename Control_T>
static void submitControllerValue(
    Control_T& inlet, ossia::value val, const score::DocumentContext& ctx)
{
  ossia::qt::run_async(&inlet, [inlet = &inlet, val = std::move(val), &ctx]() mutable {
    if(inlet->value() == val)
      return;
    CommandDispatcher<>{ctx.commandStack}.submit<Scenario::SetControllerControlValue>(
        *inlet, std::move(val), ctx);
  });
}

struct ControllerIntSpinBox
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::spinbox();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QSpinBox{parent};
    WidgetFactory::bindIntDomain(inlet, inlet, *sl);
    sl->setValue(ossia::convert<int>(inlet.value()));
    sl->setContentsMargins(0, 0, 0, 0);
    // One command per edit, not one per keystroke
    sl->setKeyboardTracking(false);

    QObject::connect(
        sl, SignalUtils::QSpinBox_valueChanged_int(), context,
        [&inlet, &ctx](int val) { submitControllerValue(inlet, val, ctx); });

    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      const int v = ossia::convert<int>(val);
      if(sl->value() != v)
      {
        QSignalBlocker b{sl};
        sl->setValue(v);
      }
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsIntSpinbox{nullptr};
    WidgetFactory::initWidgetProperties(inlet, *sl);
    WidgetFactory::bindIntDomain(slider, inlet, *sl);
    sl->setValue(ossia::convert<int>(inlet.value()));

    if(inlet.noValueChangeOnMove)
    {
      // The default for a controller: the widget only reports a value on
      // release, so a single, deferred command.
      QObject::connect(
          sl, &score::QGraphicsIntSpinbox::sliderMoved, context,
          [sl, &inlet, &ctx] { submitControllerValue(inlet, sl->value(), ctx); });
    }
    else
    {
      QObject::connect(
          sl, &score::QGraphicsIntSpinbox::sliderMoved, context, [=, &inlet, &ctx] {
        sl->moving = true;
        ctx.dispatcher.submit<Scenario::SetControllerControlValue>(
            inlet, sl->value(), ctx);
      });
      QObject::connect(
          sl, &score::QGraphicsIntSpinbox::sliderReleased, context, [&ctx, sl]() {
        ctx.dispatcher.commit();
        sl->moving = false;
      });
    }

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<int>(val));
    });

    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setExecutionValue(ossia::convert<int>(val));
    });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsIntSpinbox::resetExecution);

    return sl;
  }
};

struct ControllerLineEdit
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::lineedit();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QLineEdit{parent};
    sl->setMaxLength(std::numeric_limits<int>::max());
    sl->setText(WidgetFactory::valueText(inlet.value()));
    sl->setContentsMargins(0, 0, 0, 0);
    sl->setMaximumWidth(70);
    QObject::connect(sl, &QLineEdit::editingFinished, context, [sl, &inlet, &ctx]() {
      if(sl->text() != WidgetFactory::valueText(inlet.value()))
        submitControllerValue(inlet, sl->text().toStdString(), ctx);
    });

    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      const auto str = QString::fromStdString(ossia::convert<std::string>(val));
      if(sl->text() != str)
        sl->setText(str);
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static score::QGraphicsLineEdit* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsLineEdit{parent};
    WidgetFactory::initWidgetProperties(inlet, *sl);
    sl->setTextWidth(180.);
    sl->setDefaultTextColor(QColor{"#E0B01E"});
    sl->setCursor(score::Skin::instance().cursor(Qt::IBeamCursor));

    sl->setPlainText(WidgetFactory::valueText(inlet.value()));

    auto doc = sl->document();
    auto text = std::make_shared<WidgetFactory::ShownText>(*doc);
    auto on_edit = [text, &inlet, &ctx] {
      if(auto edit = text->takeEdit())
        submitControllerValue(inlet, std::move(*edit), ctx);
    };

    if(!inlet.noValueChangeOnMove)
    {
      QObject::connect(doc, &QTextDocument::contentsChanged, context, on_edit);
    }
    else
    {
      QObject::connect(sl, &score::QGraphicsLineEdit::editingFinished, context, on_edit);
    }

    if(auto obj = dynamic_cast<score::ResizeableItem*>(context))
    {
      QObject::connect(
          sl, &score::QGraphicsLineEdit::sizeChanged, obj,
          &score::ResizeableItem::childrenSizeChanged);
    }

    QObject::connect(
        &inlet, &Control_T::valueChanged, sl,
        [text](const ossia::value& val) { text->show(val); });

    return sl;
  }
};

struct StringListControl
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::lineedit();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto editor = new Process::StringListEditor{parent};
    editor->setValue(inlet.value());
    editor->on_edited = [&inlet, &ctx](ossia::value value) {
      // The controller command snapshots ports and cables. Deferral also keeps
      // the editor alive until its event has finished when a resize rebuilds UI.
      submitControllerValue(inlet, std::move(value), ctx);
    };
    QObject::connect(
        &inlet, &T::valueChanged, editor,
        [editor](const ossia::value& value) { editor->setValue(value); });
    return editor;
  }

  template <typename T, typename Control_T>
  static auto make_item(
      const T&, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto proxy = new QGraphicsProxyWidget{parent};
    proxy->setWidget(make_widget(inlet, ctx, nullptr, context));
    return proxy;
  }
};

template <typename Node, std::size_t N, typename Field>
  requires string_list_field<Field>
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          CustomGenericControl<Process::MultiSlider, Node, Field, avnd::field_index<N>>,
          StringListControl>
{
};

//! The columns and count bounds of a halp::value_list
template <typename Field>
struct ValueListConfig
{
  static score::ValueListColumn column(const halp::list_column& c)
  {
    score::ValueListColumn res{
        .name = QString::fromUtf8(c.name.data(), qsizetype(c.name.size())),
        .min = c.min,
        .max = c.max,
        .init = c.init,
        .integral = c.integral};
    for(std::string_view choice : c.choices)
      res.choices.push_back(QString::fromUtf8(choice.data(), qsizetype(choice.size())));
    return res;
  }

  static void configure(score::QGraphicsValueList& list)
  {
    using element_type = typename Field::element_type;
    std::vector<score::ValueListColumn> cols;
    if constexpr(requires { Field::columns(); })
    {
      for(const auto& c : Field::columns())
        cols.push_back(column(c));
    }
    else if constexpr(std::is_floating_point_v<element_type>)
    {
      cols.push_back(score::ValueListColumn{.min = 0., .max = 1., .integral = false});
    }
    else if constexpr(std::is_arithmetic_v<element_type>)
    {
      cols.push_back(score::ValueListColumn{});
    }
    else
    {
      avnd::pfr::for_each_field(element_type{}, [&]<typename F>(const F&) {
        cols.push_back(score::ValueListColumn{.integral = std::is_integral_v<F>});
      });
    }
    list.setColumns(std::move(cols));

    int min = 0;
    int max = int(Field::capacity);
    if constexpr(requires { Field::min_count(); })
      min = Field::min_count();
    if constexpr(requires { Field::max_count(); })
      max = std::min(max, int(Field::max_count()));
    list.setCountRange(min, max);

    if constexpr(requires { Field::items_per_line(); })
      list.setItemsPerLine(Field::items_per_line());
  }
};

template <typename Node, std::size_t N, typename Field>
  requires value_list_field<Field>
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          CustomGenericControl<Process::MultiSlider, Node, Field, avnd::field_index<N>>,
          WidgetFactory::ValueList<ValueListConfig<Field>>>
{
};

template <typename Node, std::size_t N, typename Field>
  requires note_matrix_field<Field>
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          CustomGenericControl<Process::MultiSlider, Node, Field, avnd::field_index<N>>,
          WidgetFactory::GraphicsListControl<score::QGraphicsNoteMatrix>>
{
};

template <typename Node, std::size_t N, typename Field>
  requires channel_mask_field<Field>
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          CustomGenericControl<Process::MultiSlider, Node, Field, avnd::field_index<N>>,
          WidgetFactory::GraphicsListControl<score::QGraphicsChannelMask>>
{
};

//! The cell names and row length of a halp::toggle_grid
template <typename Field>
struct ToggleGridConfig
{
  static void configure(score::QGraphicsToggleGrid& grid)
  {
    QStringList labels;
    for(std::string_view l : Field::labels())
      labels.push_back(QString::fromUtf8(l.data(), qsizetype(l.size())));
    int per_row = 8;
    if constexpr(requires { Field::items_per_line(); })
      per_row = Field::items_per_line();
    grid.setLabels(std::move(labels), per_row);
  }
};

template <typename Node, std::size_t N, typename Field>
  requires toggle_grid_field<Field>
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          CustomGenericControl<Process::MultiSlider, Node, Field, avnd::field_index<N>>,
          WidgetFactory::GraphicsListControl<
              score::QGraphicsToggleGrid, ToggleGridConfig<Field>>>
{
};

template <typename Node, std::size_t N, typename Field>
  requires controller_spinbox_field<Field>
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          CustomGenericControl<Process::IntSpinBox, Node, Field, avnd::field_index<N>>,
          ControllerIntSpinBox>
{
};

template <typename Node, std::size_t N, typename Field>
  requires controller_lineedit_field<Field>
struct CustomControlFactory<Node, avnd::field_reflection<N, Field>>
    : public Dataflow::WidgetInletFactory<
          CustomGenericControl<Process::LineEdit, Node, Field, avnd::field_index<N>>,
          ControllerLineEdit>
{
};

template <typename Refl>
struct controller_needs_factory : std::false_type
{
};
template <std::size_t N, typename Field>
struct controller_needs_factory<avnd::field_reflection<N, Field>>
    : std::bool_constant<
          controller_spinbox_field<Field> || controller_lineedit_field<Field>
          || string_list_field<Field> || value_list_field<Field>
          || note_matrix_field<Field> || channel_mask_field<Field>
          || toggle_grid_field<Field>>
{
};

//! The controller fields that get a CustomGenericControl, and only those
template <typename N>
using reflect_controller_controls = boost::mp11::mp_copy_if<
    typename avnd::control_input_introspection<N>::field_reflections_type,
    controller_needs_factory>;

}
