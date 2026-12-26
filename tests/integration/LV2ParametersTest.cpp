// The parameters an LV2 plug-in declares patch:writable, which are no ports, are
// controls: their value reaches each instance of the plug-in once, what the
// plug-in makes of them comes back, and both are saved. And what a port or a
// parameter says of itself: its unit, that it is a trigger, that it is not for
// the user interface.

#include <State/Address.hpp>

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/LoadPresetCommand.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Control/DefaultEffectItem.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Effect/EffectLayer.hpp>
#include <Execution/ExecutionController.hpp>
#include <LV2/ApplicationPlugin.hpp>
#include <LV2/Context.hpp>
#include <LV2/EffectModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/widgets/QGraphicsCheckBox.hpp>
#include <score/graphics/widgets/QGraphicsLineEdit.hpp>
#include <score/graphics/widgets/QGraphicsSpinbox.hpp>
#include <score/graphics/widgets/QGraphicsTextButton.hpp>
#include <score/graphics/widgets/Stepper.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/Notifications.hpp>

#include <core/command/CommandStack.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QMimeData>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <memory>
#include <vector>

namespace
{
constexpr auto uri = "urn:score:test:patch";
//! Parameters are told from ports by their ids
constexpr int32_t first_parameter_id = 0x40000000;

template <typename F>
bool spin_until(F cond, int ms = 5000)
{
  QElapsedTimer t;
  t.start();
  while(!cond())
  {
    if(t.elapsed() > ms)
      return false;
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  }
  return true;
}

void spin(int ms)
{
  spin_until([] { return false; }, ms);
}

QString bundle()
{
  return QString::fromUtf8(SCORE_TEST_LV2_BUNDLE);
}

//! What the instances of the plug-in were told
struct plugin_probe
{
  QLibrary lib{bundle() + "/score_test_gain"};
  int (*sets)(){};
  int (*instances)(){};
  int (*runs)(){};
  int (*with_text)(int, const char*){};
  int (*with_value)(int, double){};
  int (*fired)(){};
  int (*longest)(){};

  enum
  {
    File,
    Text,
    Amount,
    Count,
    On,
    Secret
  };

  plugin_probe()
  {
    resolve(sets, "score_test_patch_sets");
    resolve(instances, "score_test_patch_instances");
    resolve(runs, "score_test_patch_runs");
    resolve(with_text, "score_test_patch_with_text");
    resolve(with_value, "score_test_patch_with_value");
    resolve(fired, "score_test_patch_fired");
    resolve(longest, "score_test_patch_longest");
  }

  template <typename F>
  void resolve(F& f, const char* name)
  {
    f = reinterpret_cast<F>(lib.resolve(name));
    REQUIRE(f);
  }

  bool all_have(int i, const char* text) const
  {
    return instances() > 0 && with_text(i, text) == instances();
  }
  bool all_have(int i, double v) const
  {
    return instances() > 0 && with_value(i, v) == instances();
  }
};

void setup(
    const score::GUIApplicationContext& ctx, const QString& bundle = ::bundle(),
    const QString& uri = ::uri)
{
  auto& lv2 = ctx.applicationPlugin<LV2::ApplicationPlugin>();
  lv2.lv2_context->loadPlugins();
  LV2::PluginInfo info;
  info.bundle = bundle;
  info.uri = uri;
  info.name = uri;
  info.valid = true;
  lv2.setCachedDescriptors({info});
}

LV2::Model* find_plugin(score::Document& doc)
{
  auto& itv = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).baseInterval();
  for(auto& p : itv.processes)
    if(auto fx = qobject_cast<LV2::Model*>(&p))
      return fx;
  return nullptr;
}

LV2::Model& add_plugin(score::Document& doc, const QString& uri = ::uri)
{
  auto& itv = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc).baseInterval();
  QMimeData mime;
  Mime<Process::ProcessData>::Serializer s{mime};
  s.serialize(Process::ProcessData{Metadata<ConcreteKey_k, LV2::Model>::get(), {}, uri});
  auto& ctx = doc.context();
  REQUIRE(ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      ctx, itv, QPointF{10., 10.}, mime));
  auto* fx = find_plugin(doc);
  REQUIRE(fx);
  return *fx;
}

template <typename T = Process::ControlInlet>
T& control(LV2::Model& fx, const QString& name)
{
  for(auto* p : fx.inlets())
    if(p->name() == name)
      if(auto* c = qobject_cast<T*>(p))
        return *c;
  FAIL("no such control: " << name.toStdString());
  throw;
}

template <typename T>
T& outlet(LV2::Model& fx, const QString& name)
{
  for(auto* p : fx.outlets())
    if(p->name() == name)
      if(auto* c = qobject_cast<T*>(p))
        return *c;
  FAIL("no such outlet: " << name.toStdString());
  throw;
}

//! Another one, after `first`
LV2::Model& add_second_plugin(score::Document& doc, const LV2::Model& first)
{
  auto* p = score::test::add_process(
      doc, score::uuids::toByteArray(first.concreteKey().impl()), ::uri);
  auto* fx = qobject_cast<LV2::Model*>(p);
  REQUIRE(fx);
  REQUIRE(fx != &first);
  return *fx;
}

struct player
{
  Execution::ExecutionController& exec;
  explicit player(const score::GUIApplicationContext& ctx)
      : exec{ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution()}
  {
    exec.request_play_global(true);
    spin(300);
  }
  ~player()
  {
    exec.request_stop();
    spin(300);
  }
};

struct ExecutionUpdatesOff
{
  explicit ExecutionUpdatesOff(const score::GUIApplicationContext& ctx)
      : settings{ctx.settings<Scenario::Settings::Model>()}
      , saved{settings.getExecutionUpdate()}
  {
    settings.setExecutionUpdate(false);
  }
  ~ExecutionUpdatesOff() { settings.setExecutionUpdate(saved); }

  Scenario::Settings::Model& settings;
  const bool saved;
};

//! The plug-in has a UI as far as the document is concerned. Nothing may be
//! sent to it: no change of a control port.
struct pretend_ui
{
  LV2::Model& fx;
  explicit pretend_ui(LV2::Model& m)
      : fx{m}
  {
    fx.effectContext.ui_instance = reinterpret_cast<SuilInstance*>(this);
  }
  ~pretend_ui() { fx.effectContext.ui_instance = nullptr; }
};

//! A bundle where the plug-in with the parameters has the X11 UI of another
bool make_bundle_with_ui(const QString& dir)
{
  QFile in{bundle() + "/manifest.ttl"};
  if(!in.open(QIODevice::ReadOnly))
    return false;
  auto manifest = QString::fromUtf8(in.readAll());
  if(!manifest.contains("score_test_x11ui.so"))
    return false;
  const auto base = QUrl::fromLocalFile(bundle() + "/").toString(QUrl::FullyEncoded);
  for(const auto& name :
      QDir{bundle()}.entryList({QStringLiteral("*.so"), QStringLiteral("*.ttl")}))
    manifest.replace("<" + name + ">", "<" + base + name + ">");
  manifest += "\n<urn:score:test:patch> ui:ui <urn:score:test:x11ui#ui> .\n";
  QFile out{dir + "/manifest.ttl"};
  return out.open(QIODevice::WriteOnly) && out.write(manifest.toUtf8()) > 0;
}

template <typename Control>
std::string text(const Control& c)
{
  return ossia::convert<std::string>(c.value());
}

//! The document as a score without these controls saved it
QJsonValue without_parameters(const QJsonValue& v, int& removed)
{
  if(v.isArray())
  {
    QJsonArray res;
    for(const auto& e : v.toArray())
    {
      if(e.isObject() && e.toObject()["id"].toInt() >= first_parameter_id)
        removed++;
      else
        res.push_back(without_parameters(e, removed));
    }
    return res;
  }
  if(v.isObject())
  {
    auto o = v.toObject();
    for(auto it = o.begin(); it != o.end(); ++it)
      *it = without_parameters(*it, removed);
    return o;
  }
  return v;
}

//! The first item of this type in a node
template <typename T>
T* find_item(QGraphicsItem& item)
{
  for(auto* child : item.childItems())
  {
    if(auto* res = dynamic_cast<T*>(child))
      return res;
    if(auto* res = find_item<T>(*child))
      return res;
  }
  return nullptr;
}

bool shows(QGraphicsItem& item, const Process::Port& port)
{
  for(auto* child : item.childItems())
  {
    if(child->type() == Dataflow::PortItem::Type
       && &static_cast<Dataflow::PortItem*>(child)->port() == &port)
      return true;
    if(shows(*child, port))
      return true;
  }
  return false;
}
}

TEST_CASE("an LV2 plug-in's writable parameters are controls", "[integration][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);

    auto& file = control<Process::FileChooser>(fx, "Model (file)");
    CHECK(file.filters().contains("*.nam"));
    CHECK(file.filters().contains("*.wav"));
    CHECK(file.filters().startsWith("Model file ("));
    control<Process::LineEdit>(fx, "Text");
    auto& amount = control<Process::FloatSlider>(fx, "Amount");
    CHECK(amount.getMin() == 0.f);
    CHECK(amount.getMax() == 1.f);
    CHECK(ossia::convert<float>(amount.value()) == 0.5f);
    CHECK(control<Process::IntSlider>(fx, "Count").getMax() == 10);
    control<Process::Toggle>(fx, "On");
    // Too many values for a slider
    auto& secret = control<Process::IntSpinBox>(fx, "Secret");
    CHECK(ossia::convert<int>(secret.value()) == 2147483647);
    // Which is no float
    CHECK(ossia::convert<int>(secret.domain().get().get_min()) == 16777217);

    // It only tells this one
    for(auto* p : fx.inlets())
      CHECK(p->name() != "Status");

    // The ports keep the ids they have in the documents
    for(auto* p : fx.inlets())
    {
      const bool parameter = p->id().val() >= first_parameter_id;
      CHECK(
          parameter
          == (fx.patch_controls.end() != ossia::find_if(fx.patch_controls, [&](auto& c) {
        return c.inlet == p;
      })));
    }

    auto& level = control(fx, "Level");
    CHECK(level.valueSuffix() == " dB");
    // Shown only: declared, it would convert what existing cables send
    CHECK(!level.unit().get());
    CHECK(control(fx, "Custom").valueSuffix() == " furlong");
    CHECK(amount.valueSuffix() == "%");
    CHECK(file.valueSuffix().isEmpty());
    // A spin box shows it too, in the inspector as in the node
    {
      QWidget parent;
      auto* box = WidgetFactory::IntSpinBox::make_widget(
          secret, doc->context(), &parent, &parent);
      CHECK(box->suffix() == " Hz");
      std::unique_ptr<QGraphicsItem> node{WidgetFactory::IntSpinBox::make_item(
          secret, secret, doc->context(), nullptr, &parent)};
      const std::unique_ptr<QGraphicsItem> plain{
          new score::QGraphicsIntSpinbox{nullptr}};
      CHECK(node->boundingRect().width() > plain->boundingRect().width());
      // On one line with the longest number, next to the margins and the stepper
      const QFontMetricsF metrics{score::Skin::instance().Medium8Pt};
      CHECK(
          node->boundingRect().width() - 4. - score::Stepper::width
          >= metrics.horizontalAdvance("2147483647 Hz"));
      score::QGraphicsSpinbox real{nullptr};
      const QGraphicsItem& real_item = real;
      real.setRange(0., 48000., 0.);
      CHECK(real_item.boundingRect().width() == plain->boundingRect().width());
      real.setSuffix(" Hz");
      CHECK(
          real_item.boundingRect().width() - 4. >= metrics.horizontalAdvance("48000 Hz"));
    }

    control<Process::ImpulseButton>(fx, "Fire");

    // Not in the node, unless the patch uses it
    auto& hidden = control(fx, "Hidden");
    CHECK(hidden.hiddenInBody);
    CHECK(secret.hiddenInBody);
    CHECK(!level.hiddenInBody);

    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem;
    scene.addItem(root);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    const Process::Context& pctx = presenter->context();
    auto* item = new Process::DefaultEffectItem{false, fx, pctx, root};
    spin(100);
    CHECK(shows(*item, level));
    CHECK(shows(*item, file));
    CHECK(!shows(*item, hidden));
    CHECK(!shows(*item, secret));
    hidden.setAddress(State::parseAddressAccessor("foo:/bar").value());
    CHECK(spin_until([&] { return shows(*item, hidden); }, 2000));
    CHECK(!shows(*item, secret));
    hidden.setAddress({});
    CHECK(spin_until([&] { return !shows(*item, hidden); }, 2000));

    // The node shows what is played, which is no edit, until the end
    auto& on = control(fx, "On");
    auto& written = control(fx, "Text");
    auto* toggle = find_item<score::QGraphicsCheckBox>(*item);
    auto* field = find_item<score::QGraphicsLineEdit>(*item);
    auto* button = find_item<score::QGraphicsTextButton>(*item);
    REQUIRE(toggle);
    REQUIRE(field);
    REQUIRE(button);
    written.setValue(std::string("mine"));
    const auto no_file = button->text();
    const auto edits = doc->commandStack().size();
    on.setExecutionValue(true);
    written.setExecutionValue(std::string("played"));
    file.setExecutionValue(std::string("/some/where/amp.nam"));
    CHECK(toggle->state());
    CHECK(field->toPlainText() == "played");
    CHECK(button->text() == "amp.nam");
    field->editingFinished();
    spin(50);
    CHECK(text(written) == "mine");
    CHECK(!ossia::convert<bool>(on.value()));
    CHECK(text(file).empty());
    CHECK(doc->commandStack().size() == edits);

    // Clicked off: the document has that already, the plug-in is to have it too
    int told = 0;
    QObject::connect(
        &on, &Process::ControlInlet::valueChanged, &on, [&](const ossia::value& v) {
      told += !ossia::convert<bool>(v);
    });
    toggle->setState(false);
    toggle->toggled(false);
    CHECK(told == 1);
    CHECK(doc->commandStack().size() == edits);

    on.setExecutionValue(true);
    fx.resetExecution();
    CHECK(!toggle->state());
    CHECK(field->toPlainText() == "mine");
    CHECK(button->text() == no_file);
    field->setPlainText("edited");
    CHECK(text(written) == "edited");
    CHECK(doc->commandStack().size() > edits);
  });
}

// A mono plug-in on two channels, whose instances each set a parameter their way
TEST_CASE(
    "a parameter is set again in the instances of an LV2 plug-in that changed it",
    "[integration][execution][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    using P = plugin_probe;
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);
    fx.inlets()[0]->setAddress(State::parseAddressAccessor("audio:/in/main").value());
    auto& amount = control(fx, "Amount");
    auto& name = control(fx, "Text");

    player play{ctx};
    REQUIRE(spin_until([&] { return probe.instances() == 2; }));
    amount.setValue(0.25f);
    REQUIRE(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));

    // The first one alone: the other keeps its own
    name.setValue(std::string("first"));
    REQUIRE(spin_until([&] { return probe.with_value(P::Amount, 0.75) == 1; }));
    spin(200);
    CHECK(probe.with_value(P::Amount, 0.25) == 1);

    // Set to the value the first one has already: only the other is told, once
    int sets = probe.sets();
    amount.setValue(0.75f);
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
    spin(200);
    CHECK(probe.sets() == sets + 1);

    // The other one alone, then a preset with the value the first one has
    name.setValue(std::string("no"));
    amount.setValue(0.25f);
    REQUIRE(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
    const auto quarter = fx.savePreset();
    name.setValue(std::string("others"));
    REQUIRE(spin_until([&] { return probe.with_value(P::Amount, 0.75) == 1; }));
    spin(200);
    CHECK(probe.with_value(P::Amount, 0.25) == 1);
    fx.loadPreset(quarter);
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));

    // Both the same way: nothing is sent when it is set to that
    name.setValue(std::string("auto"));
    REQUIRE(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
    spin(200);
    sets = probe.sets();
    amount.setValue(0.75f);
    // After it: once they have this one, the other has been dealt with
    control(fx, "Count").setValue(3);
    REQUIRE(spin_until([&] { return probe.all_have(P::Count, 3); }));
    CHECK(probe.sets() == sets + probe.instances());
  });
}

TEST_CASE(
    "the writable parameters of an LV2 plug-in reach its instances and are saved",
    "[integration][execution][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    const int told = probe.sets();
    using P = plugin_probe;
    QTemporaryDir dir;
    const std::string model = dir.filePath("amp.nam").toStdString();
    const std::string other = dir.filePath("other.nam").toStdString();

    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);

    auto& file = control(fx, "Model (file)");
    file.setValue(model);
    control(fx, "Count").setValue(7);

    // What the plug-in sets is shown
    auto& amount = control(fx, "Amount");
    float shown_amount{};
    std::string shown_text;
    QObject::connect(
        &amount, &Process::ControlInlet::executionValueChanged, &amount,
        [&](const ossia::value& v) { shown_amount = ossia::convert<float>(v); });
    auto& text_control = control(fx, "Text");
    QObject::connect(
        &text_control, &Process::ControlInlet::executionValueChanged, &text_control,
        [&](const ossia::value& v) { shown_text = ossia::convert<std::string>(v); });

    // Two channels
    const auto input = State::parseAddressAccessor("audio:/in/main").value();
    fx.inlets()[0]->setAddress(input);

    {
      player play{ctx};
      // Set before the start, in each instance
      CHECK(spin_until([&] { return probe.all_have(P::File, model.c_str()); }));
      CHECK(spin_until([&] { return probe.all_have(P::Count, 7); }));
      REQUIRE(probe.instances() == 2);
      // The others were not changed: nothing to tell
      CHECK(probe.sets() - told == 2 * probe.instances());

      // While playing
      control(fx, "Text").setValue(std::string("hello"));
      control(fx, "Amount").setValue(0.25f);
      control(fx, "On").setValue(true);
      control(fx, "Secret").setValue(123456789);
      CHECK(spin_until([&] { return probe.all_have(P::Text, "hello"); }));
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
      CHECK(spin_until([&] { return probe.all_have(P::On, 1); }));
      CHECK(spin_until([&] { return probe.all_have(P::Secret, 123456789); }));
      CHECK(probe.sets() - told == 6 * probe.instances());

      // Once each: a plug-in may load a file every time it is told
      spin(300);
      CHECK(probe.sets() - told == 6 * probe.instances());

      // The plug-in sets one itself
      control(fx, "Text").setValue(std::string("auto"));
      CHECK(spin_until([&] { return shown_amount == 0.75f; }));
      // which is no edit of the document
      CHECK(ossia::convert<float>(amount.value()) == 0.25f);
      spin(200);
      CHECK(probe.sets() - told == 7 * probe.instances());
      CHECK(probe.all_have(P::Amount, 0.75));

      // A channel comes back: its instance is given what changed meanwhile
      fx.inlets()[0]->setAddress({});
      REQUIRE(spin_until([&] { return probe.instances() == 1; }));
      control(fx, "Count").setValue(3);
      control(fx, "Text").setValue(std::string("no"));
      CHECK(spin_until([&] { return probe.all_have(P::Text, "no"); }));
      amount.setValue(0.1f);
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.1); }));
      control(fx, "Text").setValue(std::string("auto"));
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
      control(fx, "Text").setValue(std::string("later"));
      control(fx, "Count").setValue(7);
      CHECK(spin_until([&] { return probe.all_have(P::Text, "later"); }));
      fx.inlets()[0]->setAddress(input);
      REQUIRE(spin_until([&] { return probe.instances() == 2; }));
      CHECK(spin_until([&] {
        return probe.all_have(P::Text, "later") && probe.all_have(P::Amount, 0.75)
               && probe.all_have(P::Count, 7);
      }));

      // Then back to the last value sent, which it no longer has
      amount.setValue(0.25f);
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));

      // It changes one at each run while the main thread is busy: the last value
      // comes back, and none of those before is given to the plug-in again
      {
        const int before = probe.sets();
        control(fx, "Text").setValue(std::string("count"));
        // Nothing processes events here
        for(int i = 0; i < 500 && !probe.all_have(P::Text, "done"); i++)
          QThread::msleep(10);
        REQUIRE(probe.all_have(P::Text, "done"));
        CHECK(spin_until([&] { return shown_text == "done"; }));
        spin(200);
        CHECK(probe.all_have(P::Text, "done"));
        CHECK(probe.sets() == before + probe.instances());
        control(fx, "Text").setValue(std::string("later"));
        CHECK(spin_until([&] { return probe.all_have(P::Text, "later"); }));
      }

      // The trigger: one run each
      CHECK(probe.fired() == 0);
      auto& fire = control(fx, "Fire");
      fire.setValue(ossia::impulse{});
      CHECK(spin_until([&] { return probe.fired() == 1; }));
      spin(200);
      CHECK(probe.fired() == 1);
      fire.setValue(ossia::impulse{});
      CHECK(spin_until([&] { return probe.fired() == 2; }));
      CHECK(probe.longest() == 1);
    }

    // Played again as it is: only the one missing from the state the instances
    // are made from is sent
    {
      const int before = probe.sets();
      player play{ctx};
      spin(300);
      CHECK(probe.sets() == before + probe.instances());
      CHECK(probe.all_have(P::Secret, 123456789));
      CHECK(probe.all_have(P::File, model.c_str()));
      CHECK(probe.all_have(P::Amount, 0.25));
    }

    // A play starts from the document, not from what the plug-in set
    {
      player play{ctx};
      control(fx, "Text").setValue(std::string("auto"));
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
      spin(100);
    }
    CHECK(ossia::convert<float>(amount.value()) == 0.25f);
    {
      player play{ctx};
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
      control(fx, "Text").setValue(std::string("later"));
      CHECK(spin_until([&] { return probe.all_have(P::Text, "later"); }));
    }

    // A state that lilv cannot write: the parameters are in the preset without it.
    // Before 0.28 lilv drops what it cannot write, and gives the rest.
    {
      {
        player play{ctx};
        control(fx, "Text").setValue(std::string("unwritable"));
        CHECK(spin_until([&] { return probe.all_have(P::Text, "unwritable"); }));
      }
      const auto preset = fx.savePreset();
      if(preset.data.contains("State"))
        WARN("this lilv writes a part of the state");
      CHECK(preset.data.contains("Parameters"));
      // Loaded while playing, after the plug-in set one itself
      {
        player play{ctx};
        control(fx, "Text").setValue(std::string("auto"));
        REQUIRE(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
        spin(100);
        CHECK(ossia::convert<float>(amount.value()) == 0.25f);
        fx.loadPreset(preset);
        CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
        CHECK(spin_until([&] { return probe.all_have(P::Text, "unwritable"); }));
      }
      control(fx, "Amount").setValue(0.9f);
      control(fx, "Text").setValue(std::string("later"));
      fx.loadPreset(preset);
      CHECK(ossia::convert<float>(control(fx, "Amount").value()) == 0.25f);
      CHECK(text(control(fx, "Text")) == "unwritable");

      control(fx, "Text").setValue(std::string("later"));
      player play{ctx};
      CHECK(spin_until([&] { return probe.all_have(P::Text, "later"); }));
    }

    // A preset whose state has another value than its parameters, loaded while
    // what it sets is what was last sent
    {
      amount.setValue(0.75f);
      const auto preset = fx.savePreset();
      CHECK(preset.data.contains("Parameters"));
      player play{ctx};
      REQUIRE(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
      fx.loadPreset(preset);
      spin(300);
      CHECK(ossia::convert<float>(amount.value()) == 0.75f);
      CHECK(probe.all_have(P::Amount, 0.75));
      amount.setValue(0.25f);
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
    }

    // Back to its default by a preset: it is a value as any other
    {
      auto& secret = control(fx, "Secret");
      const auto before = secret.value();
      secret.setValue(secret.init());
      const auto preset = fx.savePreset();
      secret.setValue(before);
      fx.loadPreset(preset);
      CHECK(secret.value() == secret.init());
      {
        player play{ctx};
        CHECK(spin_until([&] { return probe.all_have(P::Secret, 2147483647); }));
      }
      secret.setValue(before);
      player play{ctx};
      CHECK(spin_until([&] { return probe.all_have(P::Secret, 123456789); }));
    }

    // Changed when stopped: the document has it, the plug-in not yet. A preset
    // has both.
    file.setValue(other);
    {
      const auto preset = fx.savePreset();
      file.setValue(model);
      control(fx, "Amount").setValue(0.9f);
      control(fx, "Secret").setValue(20000000);
      fx.loadPreset(preset);
      // The plug-in has it, but not in its state
      CHECK(ossia::convert<int>(control(fx, "Secret").value()) == 123456789);
      CHECK(text(file) == other);
      CHECK(ossia::convert<float>(control(fx, "Amount").value()) == 0.25f);
    }

    const auto check = [&](score::Document* d) {
      REQUIRE(d);
      auto* loaded = find_plugin(*d);
      REQUIRE(loaded);
      CHECK(text(control(*loaded, "Model (file)")) == other);
      CHECK(text(control(*loaded, "Text")) == "later");
      CHECK(ossia::convert<float>(control(*loaded, "Amount").value()) == 0.25f);
      CHECK(ossia::convert<int>(control(*loaded, "Count").value()) == 7);
      CHECK(ossia::convert<bool>(control(*loaded, "On").value()));
      CHECK(ossia::convert<int>(control(*loaded, "Secret").value()) == 123456789);
    };
    const QByteArray json = score::test::save_as_json(*doc);
    check(score::test::reload_via_bytes(ctx, *doc));
    auto* reloaded = score::test::reload_via_json(ctx, *doc);
    check(reloaded);

    // Played, the instances of the reloaded one are told what it has
    {
      // Loading a document stops the playback, a bit later
      spin(50);
      player play{ctx};
      CHECK(spin_until([&] { return probe.all_have(P::File, other.c_str()); }));
      CHECK(spin_until([&] { return probe.all_have(P::Text, "later"); }));
      CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
      CHECK(spin_until([&] { return probe.all_have(P::Count, 7); }));
      CHECK(spin_until([&] { return probe.all_have(P::On, 1); }));
      CHECK(spin_until([&] { return probe.all_have(P::Secret, 123456789); }));
      CHECK(probe.instances() == 2);
    }

    // A document from before these controls: they show the state of the plug-in
    int removed = 0;
    const auto old = without_parameters(QJsonDocument::fromJson(json).object(), removed);
    // 6 controls and 3 outlets
    REQUIRE(removed == 9);
    auto* old_doc = ctx.docManager.loadDocument(
        ctx, "old", QJsonDocument{old.toObject()}.toJson(), JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    spin(50);
    REQUIRE(old_doc);
    auto* old_fx = find_plugin(*old_doc);
    REQUIRE(old_fx);
    CHECK(text(control(*old_fx, "Model (file)")) == model);
    CHECK(text(control(*old_fx, "Text")) == "later");
    CHECK(ossia::convert<int>(control(*old_fx, "Count").value()) == 7);
  });
}

TEST_CASE(
    "a preset loaded while an LV2 plug-in plays is not restored while it runs",
    "[integration][execution][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    using P = plugin_probe;
    void (*slow_restore)(int){};
    int (*overlaps)(){};
    int (*restore_runs)(){};
    float (*restored_level)(){};
    probe.resolve(slow_restore, "score_test_patch_slow_restore");
    probe.resolve(overlaps, "score_test_patch_overlaps");
    probe.resolve(restore_runs, "score_test_patch_restore_runs");
    probe.resolve(restored_level, "score_test_patch_restored_level");

    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);
    // One instance per channel: the second one goes on
    fx.inlets()[0]->setAddress(State::parseAddressAccessor("audio:/in/main").value());
    auto& name = control(fx, "Text");
    auto& level = control(fx, "Level");

    player play{ctx};
    REQUIRE(spin_until([&] { return probe.instances() == 2; }));
    name.setValue(std::string("before"));
    level.setValue(-12.f);
    REQUIRE(spin_until([&] { return probe.all_have(P::Text, "before"); }));
    const auto preset = fx.savePreset();
    name.setValue(std::string("since"));
    level.setValue(3.f);
    REQUIRE(spin_until([&] { return probe.all_have(P::Text, "since"); }));

    slow_restore(3);
    fx.loadPreset(preset);
    slow_restore(0);
    CHECK(overlaps() == 0);
    CHECK(fx.effectContext.instance_holder->restores == 1);
    // The audio thread did not wait for it
    CHECK(restore_runs() >= 3);
    CHECK(text(name) == "before");
    CHECK(ossia::convert<float>(level.value()) == -12.f);
    // Both run again, with it, and with its controls from the first run on
    CHECK(spin_until([&] { return restored_level() == -12.f; }));
    CHECK(spin_until([&] { return probe.instances() == 2; }));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "before"); }));
    name.setValue(std::string("after"));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "after"); }));
    CHECK(overlaps() == 0);
  });
}

TEST_CASE(
    "a preset of an LV2 plug-in with only ports does not interrupt it",
    "[integration][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const QString gain = "urn:score:test:gain";
    setup(ctx, bundle(), gain);
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc, gain);
    auto it = ossia::find_if(fx.inlets(), [](auto* p) {
      return qobject_cast<Process::FloatSlider*>(p);
    });
    REQUIRE(it != fx.inlets().end());
    auto& level = static_cast<Process::FloatSlider&>(**it);
    level.setValue(level.getMin());
    const auto preset = fx.savePreset();
    level.setValue(level.getMax());
    fx.loadPreset(preset);
    CHECK(ossia::convert<float>(level.value()) == level.getMin());
    CHECK(fx.effectContext.instance_holder->restores == 0);
  });
}

TEST_CASE(
    "undoing the edit of a parameter reaches the LV2 plug-in",
    "[integration][execution][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    using P = plugin_probe;
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);
    auto& amount = control(fx, "Amount");
    auto& name = control(fx, "Text");
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};

    player play{ctx};
    REQUIRE(spin_until([&] { return probe.instances() > 0; }));
    disp.submit(new Process::SetControlValue{amount, 0.25f});
    disp.submit(new Process::SetControlValue{name, std::string("edited")});
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "edited"); }));

    stack.undo();
    CHECK(text(name).empty());
    CHECK(spin_until([&] { return probe.all_have(P::Text, ""); }));
    // Back to the default: the plug-in has another value by now
    stack.undo();
    CHECK(ossia::convert<float>(amount.value()) == 0.5f);
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.5); }));
    stack.redo();
    stack.redo();
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "edited"); }));

    // The same of a preset
    const auto preset = fx.savePreset();
    disp.submit(new Process::SetControlValue{amount, 0.75f});
    disp.submit(new Process::SetControlValue{name, std::string("since")});
    CHECK(spin_until([&] { return probe.all_have(P::Text, "since"); }));
    disp.submit(new Scenario::Command::LoadPreset{fx, preset, doc->context()});
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "edited"); }));
    stack.undo();
    CHECK(ossia::convert<float>(amount.value()) == 0.75f);
    CHECK(text(name) == "since");
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "since"); }));
    stack.redo();
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.25); }));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "edited"); }));
  });
}

TEST_CASE(
    "cables drive the parameters of an LV2 plug-in",
    "[integration][execution][lv2][cable]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    using P = plugin_probe;
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);

    // Each one at every tick, the same values
    auto* js = score::test::add_process(
        *doc, QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0"), QStringLiteral(R"_(
import Score 1.0
Script {
  IntSlider { id: n; min: 0; max: 10; init: 4; objectName: "n" }
  ValueOutlet { id: file; objectName: "file" }
  ValueOutlet { id: text; objectName: "text" }
  ValueOutlet { id: amount; objectName: "amount" }
  ValueOutlet { id: count; objectName: "count" }
  ValueOutlet { id: on; objectName: "on" }
  tick: function(token, state) {
    file.value = "/some/where/cabled.nam";
    text.value = "cabled";
    amount.value = 0.125;
    count.value = n.value;
    on.value = true;
  }
})_"));
    if(!js)
      SKIP("the Javascript plug-in is not in this build");
    REQUIRE(js->outlets().size() == 5);

    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    const char* const names[]{"Model (file)", "Text", "Amount", "Count", "On"};
    for(std::size_t i = 0; i < std::size(names); i++)
      disp.submit(new Dataflow::CreateCable{
          sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton,
          *js->outlets()[i], control(fx, names[i])});

    REQUIRE(js->inlets().size() == 1);
    auto* n = qobject_cast<Process::ControlInlet*>(js->inlets()[0]);
    REQUIRE(n);

    const auto edits = doc->commandStack().size();
    player play{ctx};
    CHECK(spin_until([&] { return probe.all_have(P::File, "/some/where/cabled.nam"); }));
    CHECK(spin_until([&] { return probe.all_have(P::Text, "cabled"); }));
    CHECK(spin_until([&] { return probe.all_have(P::Amount, 0.125); }));
    CHECK(spin_until([&] { return probe.all_have(P::Count, 4); }));
    CHECK(spin_until([&] { return probe.all_have(P::On, 1); }));

    // Sent when it changes, not each time the cable repeats it
    const auto run_more = [&] {
      const int from = probe.runs();
      REQUIRE(spin_until([&] { return probe.runs() >= from + 20; }));
    };
    run_more();
    const int sets = probe.sets();
    run_more();
    CHECK(probe.sets() == sets);
    n->setValue(5);
    CHECK(spin_until([&] { return probe.all_have(P::Count, 5); }));
    run_more();
    CHECK(probe.sets() == sets + probe.instances());
    // What is played is no edit
    CHECK(doc->commandStack().size() == edits);
    CHECK(text(control(fx, "Text")).empty());
    CHECK(ossia::convert<float>(control(fx, "Amount").value()) == 0.5f);
  });
}

TEST_CASE(
    "what an LV2 plug-in only tells comes out of its outlets",
    "[integration][execution][lv2][cable]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    using P = plugin_probe;
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);

    auto& status = outlet<Process::ValueDisplay>(fx, "Status");
    auto& runs = outlet<Process::ValueDisplay>(fx, "Runs");
    auto& load = outlet<Process::Bargraph>(fx, "Load");
    CHECK(load.getMin() == 0.f);
    CHECK(load.getMax() == 100.f);
    CHECK(load.valueSuffix() == "%");
    for(auto* p : {(Process::Outlet*)&status, (Process::Outlet*)&runs,
                   (Process::Outlet*)&load})
      CHECK(p->id().val() >= first_parameter_id);
    // They are published with the type of what they show
    CHECK(status.value().get_type() == ossia::val_type::STRING);
    CHECK(runs.value().get_type() == ossia::val_type::INT);
    CHECK(load.value().get_type() == ossia::val_type::FLOAT);
    // This one can be set too: it is a control, and only that
    for(auto* p : fx.outlets())
      CHECK(p->name() != "Amount");

    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem;
    scene.addItem(root);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    auto* item = new Process::DefaultEffectItem{false, fx, presenter->context(), root};
    spin(100);
    CHECK(shows(*item, status));
    CHECK(shows(*item, load));
    QWidget parent;
    auto* label = WidgetFactory::ValueDisplay::make_widget(
        status, doc->context(), &parent, &parent);
    std::unique_ptr<QGraphicsItem> node{WidgetFactory::ValueDisplay::make_item(
        status, status, doc->context(), nullptr, &parent)};
    auto* line = find_item<score::SimpleTextItem>(*node);
    REQUIRE(line);
    const auto size = node->boundingRect();

    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& second = add_second_plugin(*doc, fx);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Dataflow::CreateCable{
        sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton, status,
        control(second, "Text")});
    disp.submit(new Dataflow::CreateCable{
        sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton, load,
        control(second, "Count")});

    const auto edits = doc->commandStack().size();
    {
      player play{ctx};
      // Asked for
      CHECK(spin_until([&] { return text(status) == "ready"; }));
      CHECK(spin_until([&] { return ossia::convert<int>(runs.value()) > 0; }));
      CHECK(spin_until([&] { return probe.with_text(P::Text, "ready") > 0; }));
      CHECK(label->text() == "ready");

      control(fx, "Text").setValue(std::string("report"));
      CHECK(spin_until([&] { return text(status) == "first line\nsecond line"; }));
      CHECK(spin_until([&] { return ossia::convert<float>(load.value()) == 25.f; }));
      CHECK(spin_until([&] {
        return probe.with_text(P::Text, "first line\nsecond line") > 0;
      }));
      CHECK(spin_until([&] { return probe.with_value(P::Count, 25) > 0; }));
    }
    CHECK(label->text() == "first line\nsecond line");
    CHECK(line->text() == "first line second line");
    CHECK(node->boundingRect() == size);
    CHECK(doc->commandStack().size() == edits);

    // What was told is not part of the document
    for(auto* p : {(Process::ControlOutlet*)&status, (Process::ControlOutlet*)&runs,
                   (Process::ControlOutlet*)&load})
    {
      const auto json
          = toValue(score::marshall<JSONObject>(static_cast<Process::Port&>(*p)));
      REQUIRE(json.IsObject());
      REQUIRE(json.HasMember("Value"));
      CHECK(JsonValue{json["Value"]}.to<ossia::value>() == ossia::value{});
    }

    // The cables are still on them once loaded
    const auto check = [&](score::Document* loaded) {
      REQUIRE(loaded);
      auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*loaded);
      REQUIRE(sm.cables.size() == 2);
      auto& procs = sm.baseInterval().processes;
      auto* a = qobject_cast<LV2::Model*>(&procs.at(fx.id()));
      REQUIRE(a);
      auto* b = qobject_cast<LV2::Model*>(&procs.at(second.id()));
      REQUIRE(b);
      const auto cabled = [&](const Process::Port& from, const Process::Port& to) {
        int n = 0;
        for(const auto& c : sm.cables)
          n += c.source().try_find(loaded->context()) == &from
               && c.sink().try_find(loaded->context()) == &to;
        return n;
      };
      CHECK(cabled(outlet<Process::ValueDisplay>(*a, "Status"), control(*b, "Text")) == 1);
      CHECK(cabled(outlet<Process::Bargraph>(*a, "Load"), control(*b, "Count")) == 1);
      // Without what was told while playing
      CHECK(text(outlet<Process::ValueDisplay>(*a, "Status")).empty());
    };
    check(score::test::reload_via_bytes(ctx, *doc));
    check(score::test::reload_via_json(ctx, *doc));
  });
}

// Saved by the released v3.9.1, with two of the test plug-in: "first" with Fire
// on, Level at -12, Custom at 0.25 and an address on Hidden, its audio cabled to
// "second", whose Level an LFO drives. The plug-in had "kept" and 0.3 of its own.
TEST_CASE("a score of v3.9.1 with an LV2 plug-in", "[integration][execution][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    using P = plugin_probe;
    QFile f{QStringLiteral(SCORE_TEST_LV2_DOCUMENTS "/v3.9.1-patch.score")};
    REQUIRE(f.open(QIODevice::ReadOnly));
    auto* doc = ctx.docManager.loadDocument(
        ctx, "v3.9.1", f.readAll(), JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    spin(50);
    REQUIRE(doc);

    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto* first = qobject_cast<LV2::Model*>(
        &sm.baseInterval().processes.at(Id<Process::ProcessModel>{2}));
    auto* second = qobject_cast<LV2::Model*>(
        &sm.baseInterval().processes.at(Id<Process::ProcessModel>{3}));
    REQUIRE(first);
    REQUIRE(second);

    CHECK(ossia::convert<float>(control(*first, "Level").value()) == -12.f);
    CHECK(ossia::convert<float>(control(*first, "Custom").value()) == 0.25f);
    CHECK(control(*first, "Hidden").address().toString() == "foo:/bar");
    CHECK(ossia::convert<float>(control(*second, "Level").value()) == 0.f);
    // The ids of the ports in that file
    const std::pair<const char*, int> ids[]{
        {"Fire", 2}, {"Level", 3}, {"Hidden", 4}, {"Custom", 5}};
    for(auto [name, id] : ids)
      CHECK(control(*first, name).id().val() == id);
    for(auto* fx : {first, second})
    {
      CHECK(text(control(*fx, "Text")) == "kept");
      CHECK(ossia::convert<float>(control(*fx, "Amount").value()) == 0.3f);
    }

    REQUIRE(sm.cables.size() == 2);
    auto& dc = doc->context();
    CHECK(
        sm.cables.at(Id<Process::Cable>{1}).source().try_find(dc)
        == first->outlets()[0]);
    CHECK(
        sm.cables.at(Id<Process::Cable>{1}).sink().try_find(dc) == second->inlets()[0]);
    CHECK(
        sm.cables.at(Id<Process::Cable>{2}).sink().try_find(dc)
        == &control(*second, "Level"));

    const int sets = probe.sets();
    player play{ctx};
    REQUIRE(spin_until([&] { return probe.instances() == 2; }));
    spin(300);
    CHECK(probe.all_have(P::Text, "kept"));
    CHECK(probe.all_have(P::Amount, 0.3));
    // They have them in their state, and what was saved for a trigger is none
    CHECK(probe.sets() == sets);
    CHECK(probe.longest() == 0);
  });
}

TEST_CASE(
    "what an LV2 plug-in sets with its UI open is an edit, shown or not",
    "[integration][execution][lv2]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    const ExecutionUpdatesOff off{ctx};
    plugin_probe probe;
    using P = plugin_probe;

    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);
    auto& amount = control(fx, "Amount");
    auto& text_control = control(fx, "Text");
    int shown = 0;
    QObject::connect(
        &amount, &Process::ControlInlet::executionValueChanged, &amount, [&] { shown++; });
    REQUIRE(ossia::convert<float>(amount.value()) == 0.5f);

    SECTION("no edit without a UI")
    {
      player play{ctx};
      text_control.setValue(std::string("auto"));
      REQUIRE(spin_until([&] { return probe.all_have(P::Amount, 0.75); }));
      spin(200);
      CHECK(ossia::convert<float>(amount.value()) == 0.5f);
      CHECK(shown == 0);
      return;
    }

    SECTION("while it plays")
    {
      const pretend_ui ui{fx};
      player play{ctx};
      text_control.setValue(std::string("auto"));
      CHECK(
          spin_until([&] { return ossia::convert<float>(amount.value()) == 0.75f; }));
    }
    SECTION("just before the stop")
    {
      const pretend_ui ui{fx};
      {
        player play{ctx};
        text_control.setValue(std::string("auto"));
        QElapsedTimer t;
        t.start();
        while(!probe.all_have(P::Text, "auto") && t.elapsed() < 5000)
          QThread::msleep(5);
        QThread::msleep(100);
      }
    }
    CHECK(ossia::convert<float>(amount.value()) == 0.75f);
    CHECK(shown == 0);

    // It is what the next play starts with
    text_control.setValue(std::string("no"));
    player play{ctx};
    CHECK(spin_until([&] { return probe.all_have(P::Text, "no"); }));
    CHECK(probe.all_have(P::Amount, 0.75));
  });
}

TEST_CASE(
    "what the user did in an LV2 UI is kept when its window closes at once",
    "[integration][execution][lv2][gui]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  if(!make_bundle_with_ui(dir.path()))
    SKIP("The test plug-ins have no X11 UI");
  qputenv("LV2_PATH", dir.path().toUtf8());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(QGuiApplication::platformName() != QLatin1String("xcb"))
      SKIP("X11 UIs are embedded on X11 only");

    setup(ctx, dir.path());
    auto& lv2 = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    // Not made when plug-ins are disabled, as in the tests
    if(!lv2.lv2_context->ui_host)
      lv2.lv2_context->ui_host
          = lv2.suil.host_new(LV2::on_uiMessage, LV2::port_index, nullptr, nullptr);
    plugin_probe probe;
    using P = plugin_probe;

    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);
    auto& amount = control(fx, "Amount");
    REQUIRE(ossia::convert<float>(amount.value()) == 0.5f);

    player play{ctx};
    Process::setupExternalUI(fx, doc->context(), true);
    REQUIRE(spin_until([&] { return fx.externalUI && fx.effectContext.ui_instance; }));
    spin(200);

    control(fx, "Text").setValue(std::string("auto"));
    // Without the event loop: no update of score comes in between
    QElapsedTimer t;
    t.start();
    while(!probe.all_have(P::Amount, 0.75) && t.elapsed() < 5000)
      QThread::msleep(5);
    REQUIRE(probe.all_have(P::Amount, 0.75));
    QThread::msleep(100);
    REQUIRE(ossia::convert<float>(amount.value()) == 0.5f);

    Process::setupExternalUI(fx, doc->context(), false);
    CHECK(!fx.effectContext.ui_instance);
    CHECK(ossia::convert<float>(amount.value()) == 0.75f);
    spin(200);
    CHECK(ossia::convert<float>(amount.value()) == 0.75f);
  });
}

TEST_CASE(
    "what an LV2 plug-in changed before its window opened is no edit",
    "[integration][execution][lv2][gui]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  if(!make_bundle_with_ui(dir.path()))
    SKIP("The test plug-ins have no X11 UI");
  qputenv("LV2_PATH", dir.path().toUtf8());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(QGuiApplication::platformName() != QLatin1String("xcb"))
      SKIP("X11 UIs are embedded on X11 only");

    setup(ctx, dir.path());
    auto& lv2 = ctx.applicationPlugin<LV2::ApplicationPlugin>();
    if(!lv2.lv2_context->ui_host)
      lv2.lv2_context->ui_host
          = lv2.suil.host_new(LV2::on_uiMessage, LV2::port_index, nullptr, nullptr);
    plugin_probe probe;
    using P = plugin_probe;

    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc);
    auto& amount = control(fx, "Amount");

    player play{ctx};
    spin(200);
    control(fx, "Text").setValue(std::string("auto"));
    // Without the event loop: the window opens before the next update
    QElapsedTimer t;
    t.start();
    while(!probe.all_have(P::Amount, 0.75) && t.elapsed() < 5000)
      QThread::msleep(5);
    REQUIRE(probe.all_have(P::Amount, 0.75));
    QThread::msleep(100);

    Process::setupExternalUI(fx, doc->context(), true);
    REQUIRE(spin_until([&] { return fx.externalUI && fx.effectContext.ui_instance; }));
    spin(200);
    CHECK(ossia::convert<float>(amount.value()) == 0.5f);
    Process::setupExternalUI(fx, doc->context(), false);
  });
}

// SCORE_TEST_LV2_BUNDLE, SCORE_TEST_LV2_URI: a plug-in with one patch:writable
// path, as Neural Amp Modeler, SCORE_TEST_LV2_FILE: a file for it.
TEST_CASE(
    "an installed LV2 plug-in loads the file its control names",
    "[integration][execution][lv2][installed]")
{
  const QString file = qEnvironmentVariable("SCORE_TEST_LV2_FILE");
  if(file.isEmpty())
    SKIP("SCORE_TEST_LV2_FILE is not set");
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    setup(
        ctx, qEnvironmentVariable("SCORE_TEST_LV2_BUNDLE"),
        qEnvironmentVariable("SCORE_TEST_LV2_URI"));
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc, qEnvironmentVariable("SCORE_TEST_LV2_URI"));
    REQUIRE(fx.patch_controls.size() == 1);
    auto& c = fx.patch_controls[0];
    auto* chooser = qobject_cast<Process::FileChooser*>(c.inlet);
    REQUIRE(chooser);
    CHECK(!chooser->filters().isEmpty());

    {
      player play{ctx};
      chooser->setValue(file.toStdString());
      const auto has_it
          = [&] { return c.in_plugin == ossia::value{file.toStdString()}; };
      CHECK(spin_until(has_it));
      // The answer of the plug-in, once its worker has loaded it
      spin(1000);
      CHECK(text(*chooser) == file.toStdString());
    }

    // Only the plug-in's own state has it in there
    int removed = 0;
    const auto old = without_parameters(
        QJsonDocument::fromJson(score::test::save_as_json(*doc)).object(), removed);
    REQUIRE(removed == 1);
    auto* loaded = ctx.docManager.loadDocument(
        ctx, "old", QJsonDocument{old.toObject()}.toJson(), JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(loaded);
    auto* fx2 = find_plugin(*loaded);
    REQUIRE(fx2);
    REQUIRE(fx2->patch_controls.size() == 1);
    CHECK(text(*fx2->patch_controls[0].inlet) == file.toStdString());
  });
}

namespace
{
//! The document as saved with the plug-in at another URI
QJsonValue with_effect(const QJsonValue& v, const QString& from, const QString& to)
{
  if(v.isArray())
  {
    QJsonArray res;
    for(const auto& e : v.toArray())
      res.push_back(with_effect(e, from, to));
    return res;
  }
  if(v.isObject())
  {
    auto o = v.toObject();
    for(auto it = o.begin(); it != o.end(); ++it)
      *it = it.key() == "Effect" && it->toString() == from ? QJsonValue{to}
                                                           : with_effect(*it, from, to);
    return o;
  }
  return v;
}

QJsonObject saved_effect(const QJsonValue& v, const QString& uri)
{
  if(v.isArray())
  {
    for(const auto& e : v.toArray())
      if(auto o = saved_effect(e, uri); !o.isEmpty())
        return o;
  }
  else if(v.isObject())
  {
    const auto o = v.toObject();
    if(o["Effect"].toString() == uri)
      return o;
    for(const auto& e : o)
      if(auto r = saved_effect(e, uri); !r.isEmpty())
        return r;
  }
  return {};
}
}

namespace
{
//! A score with the plug-in, everything set in it, and a cable to its Level
QByteArray score_with_plugin(const score::GUIApplicationContext& ctx, plugin_probe& probe)
{
  using P = plugin_probe;
  auto* doc = score::test::new_document(ctx);
  auto& fx = add_plugin(*doc);
  control(fx, "Level").setValue(-12.f);
  control(fx, "Text").setValue(std::string("kept"));
  control(fx, "Hidden").setAddress(State::parseAddressAccessor("foo:/bar").value());
  control(fx, "Custom").setExposed("mine");
  fx.metadata().setName("My amp");
  fx.metadata().setLabel("My label");

  auto* autom
      = score::test::add_process(*doc, "d2a67bd8-5d3f-404e-b6e9-e350cf2a833f", {});
  REQUIRE(autom);
  REQUIRE(autom->outlets().size() == 1);
  auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
  CommandDispatcher<>{doc->context().commandStack}.submit(new Dataflow::CreateCable{
      sm, Id<Process::Cable>{1}, Process::CableType::ImmediateGlutton,
      *autom->outlets()[0], control(fx, "Level")});
  {
    player play{ctx};
    // It has the text in its own state
    REQUIRE(spin_until([&] { return probe.all_have(P::Text, "kept"); }));
  }
  return score::test::save_as_json(*doc);
}

score::Document*
load_score(const score::GUIApplicationContext& ctx, const QJsonValue& v, const QString& name)
{
  auto* d = ctx.docManager.loadDocument(
      ctx, name, QJsonDocument{v.toObject()}.toJson(), JSONObject::type(),
      *ctx.interfaces<score::DocumentDelegateList>().begin());
  REQUIRE(d);
  return d;
}

QJsonObject json_of(score::Document& d)
{
  return QJsonDocument::fromJson(score::test::save_as_json(d)).object();
}

//! What the plug-in saved as `before` has in d, where its URI is `uri`
void check_kept(
    const char* step, score::Document& d, const QJsonObject& before, const QString& uri,
    bool missing)
{
  INFO(step);
  auto* fx = find_plugin(d);
  REQUIRE(fx);
  CHECK(fx->missing() == missing);
  const auto again = saved_effect(json_of(d), uri);
  CHECK(again["Inlets"].toArray().size() == before["Inlets"].toArray().size());
  CHECK((again["Inlets"] == before["Inlets"]));
  CHECK((again["Outlets"] == before["Outlets"]));
  CHECK((again["Metadata"] == before["Metadata"]));
  // Written back as is; a plug-in writes its own again
  if(missing)
    CHECK((again["State"] == before["State"]));

  auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(d);
  REQUIRE(sm.cables.size() == 1);
  const auto& cable = *sm.cables.begin();
  CHECK(cable.sink().try_find(d.context()) == &control(*fx, "Level"));
  auto* source = cable.source().try_find(d.context());
  REQUIRE(source);
  CHECK(source->parent() != fx);
  CHECK(source->parent()->parent() == fx->parent());
}

//! The titles and texts of the notices of missing plug-ins
std::vector<std::pair<QString, QString>> missing_told()
{
  std::vector<std::pair<QString, QString>> r;
  for(const auto& n : score::Notifications::instance().history())
    if(n.id.startsWith("lv2.missing"))
      for(int i = 0; i < n.count; i++)
        r.emplace_back(n.title, n.text);
  return r;
}
}

TEST_CASE(
    "a score with an LV2 plug-in that is not installed is saved back as it was",
    "[integration][lv2][save]")
{
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    const QString gone = "urn:score:test:gone";
    const auto here
        = QJsonDocument::fromJson(score_with_plugin(ctx, probe)).object();
    const auto before = saved_effect(here, uri);
    REQUIRE(before["State"].toString().contains("kept"));
    REQUIRE(before["Inlets"].toArray().size() > 5);

    check_kept("installed", *load_score(ctx, here, "here.score"), before, uri, false);
    spin(50);

    // Told once for each score, with the names of both
    const auto told = missing_told().size();
    auto* doc = load_score(ctx, with_effect(here, uri, gone), "first.score");
    load_score(ctx, with_effect(here, uri, "urn:score:test:other"), "second.score");
    REQUIRE(spin_until([&] { return missing_told().size() >= told + 2; }));
    spin(50);
    REQUIRE(missing_told().size() == told + 2);
    for(auto [name, id] : {std::pair{"first", "gone"}, std::pair{"second", "other"}})
    {
      INFO(name);
      CHECK(ossia::any_of(missing_told(), [&](const auto& n) {
        return n.first.contains(name)
               && n.second.endsWith(QString{"\nMy label (urn:score:test:%1)"}.arg(id));
      }));
    }
    check_kept("missing", *doc, before, gone, true);

    // An undo loads it again: nothing to say
    {
      auto& interval = score::test::base_interval(*doc);
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Scenario::Command::RemoveProcessFromInterval{
              interval, find_plugin(*doc)->id()});
      REQUIRE(!find_plugin(*doc));
      doc->commandStack().undo();
      spin(50);
      check_kept("missing, after an undo", *doc, before, gone, true);
      CHECK(missing_told().size() == told + 2);
    }

    // The crash recovery and the copies
    auto* bytes = score::test::reload_via_bytes(ctx, *doc);
    REQUIRE(bytes);
    check_kept("missing, by its bytes", *bytes, before, gone, true);

    const auto saved = with_effect(json_of(*bytes), gone, uri);
    auto* back = load_score(ctx, saved, "back.score");
    check_kept("installed again", *back, before, uri, false);

    // Without the controls that also have it, the text comes from the state
    int removed = 0;
    const auto state_only = without_parameters(saved, removed);
    REQUIRE(removed > 0);
    auto* own = load_score(ctx, state_only, "own.score");
    CHECK(text(control(*find_plugin(*own), "Text")) == "kept");
  });
}

TEST_CASE(
    "a score keeps what it has of an LV2 plug-in whose binary is gone",
    "[integration][lv2][save]")
{
  QByteArray json;
  qputenv("LV2_PATH", bundle().toUtf8());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    setup(ctx);
    plugin_probe probe;
    json = score_with_plugin(ctx, probe);
  });
  const auto here = QJsonDocument::fromJson(json).object();
  const auto before = saved_effect(here, uri);
  REQUIRE(before["State"].toString().contains("kept"));

  // Its description only, of another version that does not have the text
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString broken = dir.filePath("broken.lv2");
  REQUIRE(QDir{}.mkpath(broken));
  for(const char* name : {"manifest.ttl", "score_test_gain.ttl"})
  {
    QFile in{bundle() + '/' + name};
    REQUIRE(in.open(QIODevice::ReadOnly));
    auto content = in.readAll();
    content.replace("<urn:score:test:patch#file> , <urn:score:test:patch#text> ,",
                    "<urn:score:test:patch#file> ,");
    QFile out{broken + '/' + name};
    REQUIRE(out.open(QIODevice::WriteOnly));
    out.write(content);
  }

  qputenv("LV2_PATH", broken.toUtf8());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    setup(ctx, broken);
    REQUIRE(LV2::find_lv2_plugin(
        ctx.applicationPlugin<LV2::ApplicationPlugin>().lilv, uri));
    const auto told = missing_told().size();
    auto* doc = load_score(ctx, here, "broken.score");
    CHECK(spin_until([&] { return missing_told().size() == told + 1; }));
    check_kept("without its binary", *doc, before, uri, true);
    CHECK(!find_plugin(*doc)->hasExternalUI());
    {
      player play{ctx};
    }
    auto* bytes = score::test::reload_via_bytes(ctx, *doc);
    REQUIRE(bytes);
    check_kept("without its binary, by its bytes", *bytes, before, uri, true);
  });

  // One with a window, where the test plug-in has it
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    const QString x11 = "urn:score:test:x11ui";
    setup(ctx, broken, x11);
    auto* doc = score::test::new_document(ctx);
    auto& fx = add_plugin(*doc, x11);
    CHECK(fx.missing());
    CHECK(!fx.hasExternalUI());
  });
  qputenv("LV2_PATH", bundle().toUtf8());
}
