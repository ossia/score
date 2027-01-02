// A device that cannot be made, because its protocol is not in this build or
// refuses its settings: the score is edited, played and saved with it.
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/Commands/Update/UpdateDeviceSettings.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Execution/DocumentPlugin.hpp>

#include <score/widgets/Notifications.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <score_test/App.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Explorer.hpp>
#include <score_test/Undo.hpp>

using namespace score::test;

namespace
{
const QString missing = QStringLiteral("5a0b3ab5-6d1c-4f0b-93a0-4b3b0e0a7c11");

//! What is said of a device that cannot be made: one notification, and no dialog
struct Told
{
  std::size_t before{score::Notifications::instance().active().size()};

  void check(const QString& device) const
  {
    const auto& shown = score::Notifications::instance().active();
    REQUIRE(shown.size() == before + 1);
    CHECK(shown.back().content.kind == score::NotificationKind::Error);
    CHECK(shown.back().content.title.contains(device));
    CHECK(shown.back().count == 1);
    CHECK(!QApplication::activeModalWidget());
    CHECK(ossia::none_of(QApplication::topLevelWidgets(), [](const QWidget* w) {
      return qobject_cast<const QDialog*>(w) && w->isVisible();
    }));
  }
};

QJsonObject saved_device(const QByteArray& file)
{
  for(const auto plugin : QJsonDocument::fromJson(file)["Plugins"].toArray())
    for(const auto device : plugin.toObject()["Children"].toArray())
      if(device.toObject()["Device"].toObject()["Name"] == "dev")
        return device.toObject();
  return {};
}

struct RefusingFactory final : Device::ProtocolFactory
{
  SCORE_CONCRETE("5a0b3ab5-6d1c-4f0b-93a0-4b3b0e0a7c12")
public:
  Device::ProtocolFactory& osc;
  explicit RefusingFactory(Device::ProtocolFactory& f)
      : osc{f}
  {
  }
  QString prettyName() const noexcept override { return "Refusing"; }
  QString category() const noexcept override { return "Test"; }
  Device::DeviceEnumerators getEnumerators(const score::DocumentContext&) const override
  {
    return {};
  }
  Device::DeviceInterface* makeDevice(
      const Device::DeviceSettings& s, const Explorer::DeviceDocumentPlugin& p,
      const score::DocumentContext& ctx) override
  {
    if(s.name != "good")
      throw std::logic_error("no such port");
    return osc.makeDevice(s, p, ctx);
  }
  Device::ProtocolSettingsWidget* makeSettingsWidget() override { return nullptr; }
  Device::AddressDialog* makeAddAddressDialog(
      const Device::DeviceInterface&, const score::DocumentContext&, QWidget*) override
  {
    return nullptr;
  }
  Device::AddressDialog* makeEditAddressDialog(
      const Device::AddressSettings&, const Device::DeviceInterface&,
      const score::DocumentContext&, QWidget*) override
  {
    return nullptr;
  }
  const Device::DeviceSettings& defaultSettings() const noexcept override
  {
    return osc.defaultSettings();
  }
  void serializeProtocolSpecificSettings(
      const QVariant& v, const VisitorVariant& s) const override
  {
    osc.serializeProtocolSpecificSettings(v, s);
  }
  QVariant makeProtocolSpecificSettings(const VisitorVariant& s) const override
  {
    return osc.makeProtocolSpecificSettings(s);
  }
  bool checkCompatibility(const Device::DeviceSettings&, const Device::DeviceSettings&)
      const noexcept override
  {
    return true;
  }
};

//! What anyone does with a score that has a device that is not there
void use(const score::GUIApplicationContext& ctx, score::Document& doc)
{
  auto& plug = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
  auto& model = plug.explorer();
  QModelIndex row;
  for(int i = 0; i < model.rowCount({}); i++)
    if(auto idx = model.index(i, 0, {});
       model.data(idx, Qt::EditRole).toString() == "dev")
      row = idx;
  REQUIRE(row.isValid());
  CHECK(model.data(row, Qt::DisplayRole).toString() == "dev (not available)");
  CHECK(model.rowCount(row) == 6);
  auto device = plug.list().findDevice("dev");
  REQUIRE(device);
  CHECK(!device->connected());
  std::unique_ptr<QMimeData> drag{model.mimeData({row, model.index(0, 0, row)})};
  CHECK(drag);

  check_undo(doc, [&] {
    submit(
        doc,
        new Scenario::Command::AddOnlyProcessToInterval{
            base_interval(doc), Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(),
            QString{}, QPointF{}});
  });
  const auto file = save_as_json(doc);
  submit(doc, new Explorer::Command::Remove{plug, model.nodeFromModelIndex(row)});
  CHECK(!plug.list().findDevice("dev"));
  doc.commandStack().undo();
  CHECK(plug.list().findDevice("dev"));
  CHECK(saved_device(save_as_json(doc)) == saved_device(file));

  auto& exec = doc.context().plugin<Execution::DocumentPlugin>();
  exec.reload(true, base_interval(doc));
  QApplication::processEvents();
  run_exec(exec);
  exec.clear();

  QTemporaryDir dir;
  const QString path = dir.filePath("missing.score");
  CHECK(ctx.docManager.saveDocumentAs(doc, path));
  QFile f{path};
  REQUIRE(f.open(QIODevice::ReadOnly));
  CHECK(saved_device(f.readAll()) == saved_device(file));

  auto restored = reload_via_bytes(ctx, doc);
  REQUIRE(restored);
  CHECK(saved_device(save_as_json(*restored)) == saved_device(file));
}
}

TEST_CASE("A score with a device of a missing protocol", "[integration][devices][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = new_document(ctx);
    REQUIRE(doc);
    OscExplorer osc{doc->context()};
    auto file = save_as_json(*doc);
    const auto known
        = saved_device(file)["Device"].toObject()["Protocol"].toString().toUtf8();
    REQUIRE(!known.isEmpty());
    file.replace(known, missing.toUtf8());
    const auto device = saved_device(file);
    REQUIRE(device["Children"].toArray().size() == 6);

    const Told told;
    auto loaded = ctx.docManager.loadDocument(
        ctx, "missing", file, JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(loaded);
    QApplication::processEvents();
    told.check("dev");
    CHECK(saved_device(save_as_json(*loaded)) == device);
    use(ctx, *loaded);
  });
}

TEST_CASE(
    "A score with a device that its protocol refuses", "[integration][devices][gui]")
{
  run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& protocols = const_cast<Device::ProtocolFactoryList&>(
        ctx.interfaces<Device::ProtocolFactoryList>());
    Device::ProtocolFactory* osc_factory{};
    for(auto& f : protocols)
      if(f.prettyName() == "OSC")
        osc_factory = &f;
    REQUIRE(osc_factory);
    auto refusing = std::make_unique<RefusingFactory>(*osc_factory);
    const auto key = refusing->concreteKey();
    protocols.insert(std::move(refusing));

    auto doc = new_document(ctx);
    REQUIRE(doc);
    OscExplorer osc{doc->context()};
    auto file = save_as_json(*doc);
    file.replace(
        saved_device(file)["Device"].toObject()["Protocol"].toString().toUtf8(),
        score::uuids::toByteArray(key.impl()));

    const Told told;
    auto loaded = ctx.docManager.loadDocument(
        ctx, "refused", file, JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(loaded);
    QApplication::processEvents();
    told.check("dev");
    CHECK(saved_device(save_as_json(*loaded)) == saved_device(file));
    use(ctx, *loaded);

    // With settings that it takes, the device is there with its addresses.
    auto& plug = loaded->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = plug.list().device("dev").settings();
    settings.name = "good";
    auto specific
        = settings.deviceSpecificSettings.value<Protocols::OSCSpecificSettings>();
    QUdpSocket free;
    REQUIRE(free.bind(QHostAddress::LocalHost, 0));
    ossia_variant_alias::get<ossia::net::udp_configuration>(
        specific.configuration.transport)
        .local->port = free.localPort();
    free.close();
    settings.deviceSpecificSettings = QVariant::fromValue(specific);
    submit(*loaded, new Explorer::Command::UpdateDeviceSettings{plug, "dev", settings});
    auto good = plug.list().findDevice("good");
    REQUIRE(good);
    REQUIRE(good->getDevice());
    CHECK(ossia::net::find_node(good->getDevice()->get_root_node(), "/1/on/36"));
  });
}
