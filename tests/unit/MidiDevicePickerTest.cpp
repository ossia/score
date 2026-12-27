// The MIDI Controller's settings dialog at application level.
//
// Driven through the picker's selection model, not setSettings(): the two
// reach the preview by different paths.

#include <Device/Protocol/ProtocolList.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Library/LibrarySettings.hpp>
#include <Protocols/MCU/MCUProtocolFactory.hpp>
#include <Protocols/MCU/MCUSpecificSettings.hpp>
#include <Protocols/MIDIDevices/MidiDeviceDatabase.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QStringList>
#include <QTreeView>
#include <QTreeWidget>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>

#include <array>
#include <memory>
#include <thread>

namespace
{
QByteArray map(const char* manufacturer, const char* model)
{
  return QStringLiteral(R"_({
  "format": "score.midi-device/1",
  "manufacturer": "%1",
  "model": "%2",
  "controls": [
    {
      "name": "Volume",
      "kind": "knob",
      "group": ["Mixer"],
      "direction": "in",
      "message": { "type": "cc", "channel": 1, "number": 7 }
    },
    {
      "name": "Pan",
      "kind": "knob",
      "group": ["Mixer"],
      "direction": "in",
      "message": { "type": "cc", "channel": 1, "number": 10 }
    }
  ]
})_")
      .arg(QLatin1String{manufacturer}, QLatin1String{model})
      .toUtf8();
}

/**
 * Point the library at a package of our own: whatever maps are installed are
 * not a fixture, and with none the test would pass by having nothing to do.
 *
 * Two spellings of one brand, and a model that repeats it, as the corpus has.
 */
QString installFixture()
{
  const QString root = QDir::tempPath() + "/score-tests/midi-device-picker";
  QDir{root}.removeRecursively();

  const QString dir = root + "/packages/midi-device-maps/maps/test";
  REQUIRE(QDir{}.mkpath(dir));

  const auto write = [&dir](const QString& name, const QByteArray& text) {
    QFile f{dir + "/" + name + ".midimap.json"};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text);
  };

  write("two-knobs", map("Test", "Two Knobs"));
  write("m1", map("Korg", "M1"));
  write("minilogue", map("Korg", "minilogue"));
  write("volca", map("KORG", "Korg Volca Keys"));

  // A MIDNAM that extends another document states "?" for the model.
  write("Yamaha_PLG100_XG_Expansion", map("Yamaha", "?"));
  return root;
}

//! The row of a group, by what it shows.
QModelIndex rowNamed(QTreeView& picker, const QModelIndex& group, const QString& name)
{
  auto* model = picker.model();
  for(int r = 0; r < model->rowCount(group); r++)
    if(const auto idx = model->index(r, 0, group); idx.data().toString() == name)
      return idx;
  return {};
}

QStringList childNames(QTreeView& picker, const QModelIndex& group)
{
  QStringList names;
  auto* model = picker.model();
  for(int r = 0; r < model->rowCount(group); r++)
    names << model->index(r, 0, group).data().toString();
  return names;
}
}

TEST_CASE("choosing a description fills the preview", "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    ctx.settings<Library::Settings::Model>().setRootPath(installFixture());

    auto& db = Protocols::MIDIDevices::Database::instance();
    db.rescan();
    REQUIRE(db.devices().size() == 5);

    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);

    std::unique_ptr<Device::ProtocolSettingsWidget> widget{
        factory->makeSettingsWidget()};
    REQUIRE(widget);

    auto* picker = widget->findChild<QTreeView*>("picker");
    auto* preview = widget->findChild<QTreeWidget*>("preview");
    REQUIRE(picker);
    REQUIRE(preview);

    // One brand, one group, however its documents spell it -- and spelled the
    // way most of them do.
    auto* model = picker->model();
    REQUIRE(model->rowCount() == 4);

    // Raw MIDI first: the one row that is not a brand.
    const auto generic = model->index(0, 0);
    CHECK(generic.data().toString() == "Generic");
    CHECK(
        childNames(*picker, generic)
        == QStringList{"MIDI channel", "MIDI channel (expanded)"});

    const auto korg = model->index(1, 0);
    CHECK(korg.data().toString() == "Korg");
    CHECK(model->index(2, 0).data().toString() == "Test");

    // A document that names no model is named by the file it lives in.
    const auto yamaha = model->index(3, 0);
    CHECK(yamaha.data().toString() == "Yamaha");
    CHECK(childNames(*picker, yamaha) == QStringList{"PLG100 XG Expansion"});

    // Sorted by model, none of them saying Korg twice.
    CHECK(childNames(*picker, korg) == QStringList{"Volca Keys", "M1", "minilogue"});

    // Nothing chosen yet: the preview has nothing to show and must not pretend.
    CHECK(preview->topLevelItemCount() == 0);

    const auto idx = rowNamed(*picker, korg, "M1");
    REQUIRE(idx.isValid());

    picker->selectionModel()->setCurrentIndex(
        idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    // The description's own groups and controls, without the level naming the
    // device: this previews one description, not the assembled tree.
    REQUIRE(preview->topLevelItemCount() == 1);
    auto* group = preview->topLevelItem(0);
    CHECK(group->text(0) == "Mixer");
    CHECK(group->childCount() == 2);

    // Picking is enough: adding to the list is only needed for a chain.
    const auto settings = widget->getSettings();
    const auto midi
        = settings.deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    CHECK(midi.mode == Protocols::MCUSpecificSettings::MidiDeviceMap);
    REQUIRE(midi.maps.size() == 1);
    CHECK(midi.maps[0].map == "test/m1.midimap.json");
    CHECK(midi.maps[0].channel == 1);

    // Opening a row is how a device gets onto the port, and it goes there
    // called what the picker calls it rather than "Korg: M1".
    auto* chosen = widget->findChild<QTreeWidget*>("chosen");
    REQUIRE(chosen);
    REQUIRE(chosen->topLevelItemCount() == 0);

    picker->doubleClicked(idx);
    REQUIRE(chosen->topLevelItemCount() == 1);
    CHECK(chosen->topLevelItem(0)->text(0) == "M1");
    CHECK(chosen->topLevelItem(0)->text(1) == "1");

    // Eight of one controller on one port is an ordinary rig: each opening
    // puts another on the next free channel.
    for(int i = 2; i <= 8; i++)
    {
      picker->doubleClicked(idx);
      REQUIRE(chosen->topLevelItemCount() == i);
      CHECK(chosen->topLevelItem(i - 1)->text(0) == "M1");
      CHECK(chosen->topLevelItem(i - 1)->text(1) == QString::number(i));
    }

    // A cable carries sixteen channels and no more, and the button that would
    // add a seventeenth says so rather than doing nothing.
    for(int i = 9; i <= 20; i++)
      picker->doubleClicked(idx);
    CHECK(chosen->topLevelItemCount() == 16);

    QPushButton* add{};
    for(auto* b : widget->findChildren<QPushButton*>())
      if(b->text() == QObject::tr("Add instrument"))
        add = b;
    REQUIRE(add);
    CHECK(!add->isEnabled());

    while(chosen->topLevelItemCount() > 1)
      delete chosen->topLevelItem(chosen->topLevelItemCount() - 1);

    // A raw channel goes on the port beside a description, and previews the
    // nodes it would build rather than nothing.
    const auto raw = rowNamed(*picker, generic, "MIDI channel (expanded)");
    REQUIRE(raw.isValid());
    CHECK(raw.data(Qt::ToolTipRole).toString().contains("control"));
    CHECK(raw.siblingAtColumn(1).data(Qt::ToolTipRole) == raw.data(Qt::ToolTipRole));

    picker->selectionModel()->setCurrentIndex(
        raw, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    REQUIRE(preview->topLevelItemCount() == 5);
    CHECK(preview->topLevelItem(0)->text(0) == "on");
    CHECK(preview->topLevelItem(0)->childCount() == 1);
    CHECK(preview->topLevelItem(4)->text(0) == "pitchbend");

    // Beside, not on top of: a channel carries one device, and the M1 already
    // has channel 1.
    picker->doubleClicked(raw);
    REQUIRE(chosen->topLevelItemCount() == 2);
    CHECK(chosen->topLevelItem(1)->text(0) == "MIDI channel (expanded)");
    CHECK(chosen->topLevelItem(1)->text(1) == "2");

    const auto both = widget->getSettings()
                          .deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    REQUIRE(both.maps.size() == 2);
    CHECK(both.maps[1].map == "generic:channel+all");
  });
}

TEST_CASE(
    "dropping a filtered configuration adds it to the next free MIDI channel",
    "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    ctx.settings<Library::Settings::Model>().setRootPath(installFixture());
    Protocols::MIDIDevices::Database::instance().rescan();
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    std::unique_ptr<Device::ProtocolSettingsWidget> widget{
        factory->makeSettingsWidget()};
    auto* picker = widget->findChild<QTreeView*>("picker");
    auto* chosen = widget->findChild<QTreeWidget*>("chosen");
    REQUIRE(picker);
    REQUIRE(chosen);
    auto* filter = qobject_cast<QSortFilterProxyModel*>(picker->model());
    REQUIRE(filter);
    filter->setFilterFixedString("M1");
    const auto brand = filter->index(0, 0);
    const auto device = rowNamed(*picker, brand, "M1");
    REQUIRE(device.isValid());
    const auto configuration = device.siblingAtColumn(1);
    auto* target = chosen->viewport();
    const auto drop = [&](const QMimeData& data) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
      const QPointF pos{10, 5};
#else
      const QPoint pos{10, 5};
#endif
      QDragEnterEvent enter{pos, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(target, &enter);
      if(!enter.isAccepted())
        return false;
      QDragMoveEvent move{pos, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(target, &move);
      QDropEvent release{
          QPointF{pos}, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(target, &release);
      return move.isAccepted() && release.isAccepted();
    };
    CHECK(picker->dragEnabled());
    CHECK(target->acceptDrops());
    CHECK(filter->supportedDragActions() == Qt::CopyAction);
    std::unique_ptr<QMimeData> group{filter->mimeData({brand})};
    CHECK_FALSE(group);
    QMimeData text;
    text.setText("test/m1.midimap.json");
    CHECK_FALSE(drop(text));
    REQUIRE(chosen->topLevelItemCount() == 0);
    std::unique_ptr<QMimeData> preset{filter->mimeData({configuration})};
    REQUIRE(preset);
    REQUIRE_FALSE(preset->formats().empty());
    QMimeData missing;
    missing.setData(preset->formats().front(), "test/unknown.midimap.json");
    CHECK_FALSE(drop(missing));
    REQUIRE(drop(*preset));
    REQUIRE(chosen->topLevelItemCount() == 1);
    CHECK(chosen->topLevelItem(0)->text(0) == "M1");
    chosen->topLevelItem(0)->setText(1, "3");
    std::unique_ptr<QMimeData> row{filter->mimeData({device, configuration})};
    REQUIRE(row);
    REQUIRE(drop(*row));
    const auto settings
        = widget->getSettings()
              .deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    REQUIRE(settings.maps.size() == 2);
    CHECK(settings.maps[0].channel == 3);
    CHECK(settings.maps[1].channel == 1);
    CHECK(settings.maps[1].map == "test/m1.midimap.json");
    CHECK(filter->rowCount(brand) == 1);
    for(int i = 2; i < 16; ++i)
      REQUIRE(drop(*row));
    CHECK_FALSE(drop(*row));
    CHECK(chosen->topLevelItemCount() == 16);
    chosen->setCurrentItem(chosen->topLevelItem(1));
    auto* remove = widget->findChild<QPushButton*>("removeInstrument");
    REQUIRE(remove);
    auto* removeSurface = widget->findChild<QPushButton*>("mcuRemoveSurface");
    REQUIRE(removeSurface);
    CHECK_FALSE(removeSurface->isEnabled());
    remove->click();
    REQUIRE(chosen->topLevelItemCount() == 15);
    filter->setFilterFixedString("expanded");
    const auto generic = filter->index(0, 0, filter->index(0, 0));
    REQUIRE(generic.isValid());
    std::unique_ptr<QMimeData> channel{filter->mimeData({generic})};
    REQUIRE(channel);
    REQUIRE(drop(*channel));
    const auto restored
        = widget->getSettings()
              .deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    REQUIRE(restored.maps.size() == 16);
    CHECK(restored.maps.back().map == "generic:channel+all");
    CHECK(restored.maps.back().channel == 1);
  });
}

TEST_CASE("a document that names no mode is a Mackie Control", "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);

    // Through the factory, which is the path a document load takes.
    const auto read = [&](const char* text) {
      rapidjson::Document doc;
      doc.Parse(text);
      REQUIRE(!doc.HasParseError());
      JSONWriter wrt{doc};
      return factory->makeProtocolSpecificSettings(wrt.toVariant())
          .value<Protocols::MCUSpecificSettings>();
    };

    // What a released score wrote: ports and an API, and nothing about a mode
    // or a device map, neither of which existed then.
    const auto old = read(R"_({"API": 0, "Input": [], "Output": []})_");
    CHECK(old.mode == Protocols::MCUSpecificSettings::MCU);
    CHECK(old.maps.empty());
    const auto raw = read(R"_({
      "API": 3,
      "Input": [{"Port": 3, "Manufacturer":"", "DeviceName":"Desk", "PortName":"In", "DisplayName":"In"}],
      "Output": [{"Port": 4, "Manufacturer":"", "DeviceName":"Desk", "PortName":"Out", "DisplayName":"Out"}]
    })_");
    REQUIRE(raw.validChain());
    CHECK(raw.surfaceApi(0) == libremidi::API::ALSA_RAW);
    CHECK(raw.output_handle[0].api == libremidi::API::ALSA_RAW);

    // And one that does name it keeps what it says.
    const auto mapped = read(R"_({
      "API": 0, "Input": [], "Output": [],
      "Mode": 1, "Maps": ["test/m1.midimap.json"], "Channels": [4]
    })_");
    CHECK(mapped.mode == Protocols::MCUSpecificSettings::MidiDeviceMap);
    REQUIRE(mapped.maps.size() == 1);
    CHECK(mapped.maps[0].map == "test/m1.midimap.json");
    CHECK(mapped.maps[0].channel == 4);
  });
}

TEST_CASE("taking the last device off the port leaves it empty", "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    ctx.settings<Library::Settings::Model>().setRootPath(installFixture());
    Protocols::MIDIDevices::Database::instance().rescan();

    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    std::unique_ptr<Device::ProtocolSettingsWidget> widget{
        factory->makeSettingsWidget()};

    auto* picker = widget->findChild<QTreeView*>("picker");
    auto* chosen = widget->findChild<QTreeWidget*>("chosen");
    REQUIRE(picker);
    REQUIRE(chosen);

    auto* model = picker->model();
    QModelIndex korg;
    for(int r = 0; r < model->rowCount(); r++)
      if(model->index(r, 0).data().toString() == "Korg")
        korg = model->index(r, 0);
    REQUIRE(korg.isValid());

    const auto m1 = rowNamed(*picker, korg, "M1");
    const auto mini = rowNamed(*picker, korg, "minilogue");
    REQUIRE(m1.isValid());
    REQUIRE(mini.isValid());

    // A channel carries one device, whichever description it is: two different
    // maps must not both land on channel 1.
    picker->doubleClicked(m1);
    picker->doubleClicked(mini);
    REQUIRE(chosen->topLevelItemCount() == 2);
    CHECK(chosen->topLevelItem(0)->text(1) == "1");
    CHECK(chosen->topLevelItem(1)->text(1) == "2");

    // Go through Qt's real delegate: a spinbox delegate is not enough if
    // the item flags prevent the view from ever opening it.
    widget->resize(610, 415);
    widget->show();
    QApplication::processEvents();
    chosen->setCurrentItem(chosen->topLevelItem(0), 1);
    chosen->setFocus();
    auto editChannel = [&](int n) {
      QKeyEvent edit{QEvent::KeyPress, Qt::Key_F2, Qt::NoModifier};
      QApplication::sendEvent(chosen, &edit);
      auto* editor = qobject_cast<QSpinBox*>(chosen->focusWidget());
      REQUIRE(editor);
      editor->setValue(n);
      QKeyEvent commit{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
      QApplication::sendEvent(editor, &commit);
      QApplication::processEvents();
    };
    editChannel(7);
    CHECK(chosen->topLevelItem(0)->text(1) == "7");
    auto edited = widget->getSettings()
                      .deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    REQUIRE(edited.maps.size() == 2);
    CHECK(edited.maps[0].channel == 7);
    editChannel(2);
    auto duplicate = widget->getSettings();
    auto conflict
        = duplicate.deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    conflict.input_handle.emplace_back().port = 42;
    duplicate.deviceSpecificSettings = QVariant::fromValue(conflict);
    CHECK_FALSE(factory->checkCompatibility(duplicate, {}));
    CHECK(widget->validationError().contains("2"));
    editChannel(7);
    CHECK_FALSE(widget->validationError().contains("already"));
    conflict.maps[0].channel = 7;
    duplicate.deviceSpecificSettings = QVariant::fromValue(conflict);
    CHECK(factory->checkCompatibility(duplicate, {}));

    // Through the button, which is the only way a user has of doing it.
    auto* remove = widget->findChild<QPushButton*>("removeInstrument");
    REQUIRE(remove);

    const auto pressRemove = [&](int row) {
      chosen->setCurrentItem(chosen->topLevelItem(row));
      remove->click();
    };

    pressRemove(1);
    pressRemove(0);
    REQUIRE(chosen->topLevelItemCount() == 0);

    // An empty list is a port with nothing on it, not a list that was never
    // filled in: the device the user just took off must not come back.
    const auto midi = widget->getSettings()
                          .deviceSpecificSettings.value<Protocols::MCUSpecificSettings>();
    CHECK(midi.maps.empty());
  });
}

TEST_CASE("a package installed after the first scan is found", "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // An empty packages folder, scanned: this is score started before the
    // MIDI device maps package exists, which is every first run.
    const QString root = QDir::tempPath() + "/score-tests/midi-device-late-install";
    QDir{root}.removeRecursively();
    REQUIRE(QDir{}.mkpath(root + "/packages"));

    ctx.settings<Library::Settings::Model>().setRootPath(root);

    auto& db = Protocols::MIDIDevices::Database::instance();
    db.rescan();
    REQUIRE(db.devices().empty());

    // The package manager unpacks into that folder, from inside this very
    // process: nothing restarts, and nothing tells the database.
    const QString dir = root + "/packages/midi-device-maps/maps/test";
    REQUIRE(QDir{}.mkpath(dir));
    QFile f{dir + "/m1.midimap.json"};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(map("Korg", "M1"));
    f.close();

    // Reading the database again must not keep answering from the old scan.
    db.refreshIfStale();
    REQUIRE(db.devices().size() == 1);
    CHECK(db.devices()[0].name() == "M1");

    // And the dialog that lists them shows it without a restart.
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    std::unique_ptr<Device::ProtocolSettingsWidget> widget{
        factory->makeSettingsWidget()};
    REQUIRE(widget);

    auto* picker = widget->findChild<QTreeView*>("picker");
    REQUIRE(picker);
    QModelIndex korg;
    for(int r = 0; r < picker->model()->rowCount(); r++)
      if(picker->model()->index(r, 0).data().toString() == "Korg")
        korg = picker->model()->index(r, 0);
    REQUIRE(korg.isValid());
    CHECK(childNames(*picker, korg) == QStringList{"M1"});

    // A second read must not pay for another scan: the folders have not
    // changed, so the new name of the file's device is not read.
    REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(map("Korg", "M3"));
    f.close();
    db.refreshIfStale();
    REQUIRE(db.devices().size() == 1);
    CHECK(db.devices()[0].name() == "M1");

    db.rescan();
    REQUIRE(db.devices().size() == 1);
    CHECK(db.devices()[0].name() == "M3");
  });
}

TEST_CASE("a map added while the folders are scanned is found", "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const QString root = QDir::tempPath() + "/score-tests/midi-device-scan-race";
    QDir{root}.removeRecursively();
    const QString maps = root + "/packages/midi-device-maps/maps";
    const auto write = [](const QString& path, const QByteArray& content) {
      QFile f{path};
      return f.open(QIODevice::WriteOnly) && f.write(content) == content.size();
    };

    constexpr int sources = 8;
    for(int s = 0; s < sources; s++)
    {
      const QString dir = maps + "/source" + QString::number(s);
      REQUIRE(QDir{}.mkpath(dir));
      for(int i = 0; i < 25; i++)
        REQUIRE(write(
            dir + QString("/m%1.midimap.json").arg(i),
            map("Korg", QByteArray{"M"}.append(QByteArray::number(i)).constData())));
    }

    ctx.settings<Library::Settings::Model>().setRootPath(root);
    auto& db = Protocols::MIDIDevices::Database::instance();
    db.rescan();
    std::size_t expected = db.devices().size();
    REQUIRE(expected == sources * 25);

    for(int round = 0; round < 100; round++)
    {
      const QString path = maps
                           + QString("/source%1/late%2.midimap.json")
                                 .arg(round % sources)
                                 .arg(round);
      REQUIRE(write(root + "/late", map("Korg", "Late")));

      std::thread writer{[&] {
        std::this_thread::sleep_for(std::chrono::microseconds(100 * (round % 50)));
        QFile::rename(root + "/late", path);
      }};
      db.rescan();
      writer.join();

      expected++;
      db.refreshIfStale();
      INFO("round " << round);
      REQUIRE(db.devices().size() == expected);
    }
  });
}

TEST_CASE(
    "device maps can leave an unavailable backend without losing the map",
    "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    std::unique_ptr<Device::ProtocolSettingsWidget> widget{
        factory->makeSettingsWidget()};
    using Settings = Protocols::MCUSpecificSettings;
    Settings s;
    s.api = libremidi::API::DUMMY;
    s.maps.push_back({"generic:channel", 7});
    auto& in = s.input_handle.emplace_back();
    in.api = s.api;
    in.port = 93;
    in.display_name = "Saved input";
    widget->setSettings({factory->concreteKey(), "Desk", QVariant::fromValue(s)});
    auto* backend = widget->findChild<QComboBox*>("mcuBackend");
    auto* input = widget->findChild<QComboBox*>("midiInput");
    REQUIRE(backend);
    REQUIRE(input);
    REQUIRE(backend->isVisibleTo(widget.get()));
    CHECK(backend->currentData().toInt() == int(s.api));
    CHECK(input->currentText().contains("offline"));
    if(backend->count() < 2)
      return;
    int old = backend->currentIndex();
    backend->setCurrentIndex(old == 0 ? 1 : 0);
    CHECK(input->currentIndex() == 0);
    auto read
        = [&] { return widget->getSettings().deviceSpecificSettings.value<Settings>(); };
    CHECK(read().api != s.api);
    CHECK(read().maps == s.maps);
    if(input->count() > 1)
    {
      input->setCurrentIndex(1);
      auto switched = read();
      REQUIRE(switched.input_handle.size() == 1);
      CHECK(switched.input_handle.front().api == switched.api);
      CHECK(widget->validationError().isEmpty());
    }
    backend->setCurrentIndex(old);
    auto restored = read();
    REQUIRE(restored.input_handle.size() == 1);
    CHECK(restored.input_handle.front().port == 93);
    CHECK(restored.maps == s.maps);
  });
}

TEST_CASE("MCU chains keep paired ports in desktop order", "[mididevice][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Protocols::MCUProtocolFactory::static_concreteKey());
    REQUIRE(factory);
    std::unique_ptr<Device::ProtocolSettingsWidget> widget{
        factory->makeSettingsWidget()};
    using Settings = Protocols::MCUSpecificSettings;
    Settings settings;
    settings.mode = Settings::MCU;
    settings.api = libremidi::midi1::default_api();
    for(int i = 0; i < 2; ++i)
    {
      auto& in = settings.input_handle.emplace_back();
      auto& out = settings.output_handle.emplace_back();
      in.api = out.api = settings.api;
      in.container = out.container = std::string{"usb-"} + std::to_string(i);
      in.device = out.device = std::string{"endpoint-"} + std::to_string(i);
      in.port = 100 + i;
      out.port = 200 + i;
      in.display_name = "Offline input " + std::to_string(i);
      out.display_name = "Offline output " + std::to_string(i);
    }
    Device::DeviceSettings device{
        factory->concreteKey(), "Desk", QVariant::fromValue(settings)};
    REQUIRE(factory->checkCompatibility(device, {}));
    widget->setSettings(device);
    auto* chain = widget->findChild<QTreeWidget*>("mcuChain");
    REQUIRE(chain);
    REQUIRE(chain->topLevelItemCount() == 2);
    auto click = [&](const QString& name) {
      for(auto* button : widget->findChildren<QPushButton*>())
      {
        if(button->text() == name && button->isVisibleTo(widget.get()))
        {
          REQUIRE(button->isEnabled());
          button->click();
          return;
        }
      }
      FAIL("Missing button");
    };
    widget->resize(610, 415);
    widget->show();
    QApplication::processEvents();
    REQUIRE(chain->isVisible());
    auto* backend = widget->findChild<QComboBox*>("mcuBackend");
    auto* input = widget->findChild<QComboBox*>("midiInput");
    auto* output = widget->findChild<QComboBox*>("midiOutput");
    REQUIRE(backend);
    REQUIRE(input);
    REQUIRE(output);
    auto* mode = widget->findChild<QComboBox*>("controllerKind");
    REQUIRE(mode);
    mode->setFocus();
    for(QWidget* next : std::array<QWidget*, 4>{backend, input, output, chain})
    {
      QKeyEvent tab{QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier};
      QApplication::sendEvent(widget->focusWidget(), &tab);
      CHECK(widget->focusWidget() == next);
    }
    CHECK(backend->y() < input->y());
    CHECK(input->y() < output->y());
    CHECK(output->y() < chain->mapTo(widget.get(), QPoint{}).y());
    CHECK(chain->topLevelItem(0)->text(5) == "Offline");
    CHECK(chain->topLevelItem(1)->text(5) == "Offline");
    CHECK(widget->validationError().isEmpty());
    if(backend->count() > 1)
    {
      const int original = backend->currentIndex();
      backend->setCurrentIndex((original + 1) % backend->count());
      CHECK_FALSE(widget->validationError().isEmpty());
      backend->setCurrentIndex(original);
      CHECK(widget->validationError().isEmpty());
      REQUIRE(
          widget->getSettings().deviceSpecificSettings.value<Settings>().validChain());
    }
    click("Move down");
    CHECK(chain->topLevelItem(0)->text(5) == "Offline");
    CHECK(chain->topLevelItem(1)->text(5) == "Offline");
    CHECK(chain->currentIndex().row() == 1);
    JSONReader reader;
    reader.stream.StartObject();
    factory->serializeProtocolSpecificSettings(
        widget->getSettings().deviceSpecificSettings, reader.toVariant());
    reader.stream.EndObject();
    rapidjson::Document json;
    json.Parse(reader.toByteArray().constData());
    REQUIRE(!json.HasParseError());
    JSONWriter writer{json};
    device.deviceSpecificSettings
        = factory->makeProtocolSpecificSettings(writer.toVariant());
    widget->setSettings(device);
    auto saved = widget->getSettings().deviceSpecificSettings.value<Settings>();
    REQUIRE(saved.validChain());
    REQUIRE(saved.input_handle.size() == 2);
    CHECK(saved.input_handle[0].port == 101);
    CHECK(saved.input_handle[0].container == settings.input_handle[1].container);
    CHECK(saved.output_handle[0].device == settings.output_handle[1].device);
    QByteArray bytes;
    DataStreamReader binary{&bytes};
    factory->serializeProtocolSpecificSettings(
        device.deviceSpecificSettings, binary.toVariant());
    DataStreamWriter restore{bytes};
    const auto decoded
        = factory->makeProtocolSpecificSettings(restore.toVariant()).value<Settings>();
    REQUIRE(decoded.input_handle.size() == 2);
    REQUIRE(decoded.output_handle.size() == 2);
    CHECK(decoded.input_handle[1].container == saved.input_handle[1].container);
    CHECK(decoded.output_handle[0].device == saved.output_handle[0].device);
    auto peer = device;
    peer.name = "Other";
    CHECK_FALSE(factory->checkCompatibility(device, peer));
    CHECK(saved.output_handle[0].port == 201);
    CHECK(saved.input_handle[1].port == 100);
    CHECK(saved.output_handle[1].port == 200);
    const auto position = input->pos();
    click("Add surface");
    QApplication::processEvents();
    CHECK(input->pos() == position);
    CHECK(widget->validationError().contains("3"));
    CHECK(chain->topLevelItem(0)->text(5) == "Offline");
    CHECK(chain->topLevelItemCount() == 3);
    CHECK_FALSE(factory->checkCompatibility(widget->getSettings(), {}));
    click("Remove");
    REQUIRE(factory->checkCompatibility(widget->getSettings(), {}));
    click("Move up");
    click("Remove");
    saved = widget->getSettings().deviceSpecificSettings.value<Settings>();
    REQUIRE(saved.input_handle.size() == 1);
    CHECK(saved.input_handle[0].port == 101);
    CHECK(saved.output_handle[0].port == 201);
    QApplication::processEvents();
    REQUIRE(chain->isVisible());
    REQUIRE(chain->topLevelItemCount() == 1);
    const auto* label = widget->findChild<QLabel*>("mcuSurfaceLabel");
    REQUIRE(label);
    CHECK(label->text() == "Surface 1");
    CHECK(chain->topLevelItem(0)->text(0) == "1");
    CHECK(chain->topLevelItem(0)->text(1) == "1-8");
    CHECK(chain->topLevelItem(0)->text(5) == "Offline");
    auto* remove = widget->findChild<QPushButton*>("mcuRemoveSurface");
    auto* up = widget->findChild<QPushButton*>("mcuMoveUp");
    auto* down = widget->findChild<QPushButton*>("mcuMoveDown");
    REQUIRE(remove);
    REQUIRE(up);
    REQUIRE(down);
    for(auto* button : {remove, up, down})
    {
      CHECK(button->isVisible());
      CHECK_FALSE(button->isEnabled());
    }
    CHECK_FALSE(chain->topLevelItem(0)->toolTip(5).isEmpty());
    const auto listGeometry = chain->geometry();
    const int statusPosition = chain->columnViewportPosition(5);
    const auto actionGeometry = remove->geometry();
    const auto firstInput = input->currentText();
    const auto firstOutput = output->currentText();
    click("Add surface");
    QApplication::processEvents();
    CHECK(chain->geometry() == listGeometry);
    CHECK(remove->geometry() == actionGeometry);
    CHECK(input->pos() == position);
    REQUIRE(chain->topLevelItemCount() == 2);
    CHECK(chain->currentIndex().row() == 1);
    CHECK(label->text() == "Surface 2");
    CHECK(chain->topLevelItem(1)->text(0) == "2");
    CHECK(chain->topLevelItem(1)->text(1) == "9-16");
    CHECK(chain->columnViewportPosition(5) == statusPosition);
    CHECK(chain->topLevelItem(1)->text(5) == "No ports");
    CHECK(chain->topLevelItem(1)->toolTip(5).isEmpty());
    CHECK(input->currentIndex() == 0);
    CHECK(output->currentIndex() == 0);
    CHECK(remove->isEnabled());
    CHECK(up->isEnabled());
    CHECK_FALSE(down->isEnabled());
    chain->setCurrentItem(chain->topLevelItem(0));
    CHECK(label->text() == "Surface 1");
    CHECK(input->currentText() == firstInput);
    CHECK(output->currentText() == firstOutput);
    chain->setCurrentItem(chain->topLevelItem(1));
    click("Remove");
    QApplication::processEvents();
    CHECK(chain->isVisible());
    CHECK(chain->geometry() == listGeometry);
    CHECK(remove->geometry() == actionGeometry);
    CHECK_FALSE(remove->isEnabled());
    CHECK(widget->validationError().isEmpty());
    settings.input_handle[1] = settings.input_handle[0];
    device.deviceSpecificSettings = QVariant::fromValue(settings);
    widget->setSettings(device);
    CHECK(widget->validationError().contains("input"));
    CHECK(widget->validationError().contains("1"));
    CHECK(widget->validationError().contains("2"));
    CHECK(chain->topLevelItem(1)->text(5) == "Conflict");
    CHECK_FALSE(settings.validChain());
    settings.input_handle[1].port = 101;
    settings.output_handle[1] = settings.output_handle[0];
    device.deviceSpecificSettings = QVariant::fromValue(settings);
    widget->setSettings(device);
    CHECK(widget->validationError().contains("same MIDI output"));
    settings.output_handle.pop_back();
    CHECK_FALSE(settings.validChain());
  });
}

TEST_CASE(
    "MCU chains distinguish name-addressed ports and refuse ambiguous replacements",
    "[mididevice]")
{
  using namespace Protocols;
  for(auto api : {libremidi::API::JACK_MIDI, libremidi::API::WINDOWS_UWP})
  {
    MCUSpecificSettings s;
    s.mode = MCUSpecificSettings::MCU;
    for(const auto* name : {"A", "B"})
    {
      auto& in = s.input_handle.emplace_back();
      auto& out = s.output_handle.emplace_back();
      in.api = out.api = api;
      in.port = out.port = 0;
      in.port_name = out.port_name = name;
    }
    CHECK(s.validChain());
    s.output_handle[1] = s.output_handle[0];
    CHECK_FALSE(s.validChain());
  }
  std::vector<libremidi::input_port> saved(2);
  for(int i = 0; i < 2; ++i)
  {
    saved[i].api = libremidi::API::ALSA_SEQ;
    saved[i].port = 20 + i;
    saved[i].device_name = "BCF2000";
    saved[i].port_name = "BCF2000 MIDI 1";
  }
  auto live = saved;
  auto all = [](int) { return true; };
  CHECK(MCUPorts::resolve(saved, 1, live, all) == 1);
  CHECK(MCUPorts::resolve(saved, 0, live, [](int i) { return i != 0; }) == -1);
  live.erase(live.begin());
  CHECK(MCUPorts::resolve(saved, 0, live, all) == -1);
  CHECK(MCUPorts::resolve(saved, 1, live, all) == 0);
  live.front().port = 24;
  CHECK(MCUPorts::resolve(saved, 1, live, all) == -1);
  saved.pop_back();
  CHECK(MCUPorts::resolve(saved, 0, live, all) == 0);
  live.front().port = 20;
  live.front().port_name = "Different port";
  CHECK(MCUPorts::resolve(saved, 0, live, all) == -1);
}

TEST_CASE("MCU identical devices do not follow a recycled client number", "[mididevice]")
{
  using namespace Protocols;
  // udev makes a serial from the vendor and the model for a unit without one.
  for(const char* serial : {"", "BEHRINGER_BCF2000"})
  {
    CAPTURE(serial);
    std::vector<libremidi::input_port> saved(2);
    for(int i = 0; i < 2; ++i)
    {
      saved[i].api = libremidi::API::ALSA_SEQ;
      saved[i].port = 20 + 4 * i;
      saved[i].serial = serial;
      saved[i].device_name = "BCF2000";
      saved[i].port_name = "BCF2000 MIDI 1";
    }
    auto live = saved;
    live[0].port = 24;
    live[1].port = 28;
    auto all = [](int) { return true; };
    CHECK(MCUPorts::resolve(saved, 0, live, all) == -1);
    CHECK(MCUPorts::resolve(saved, 1, live, all) == -1);
    MCUSpecificSettings first, second;
    first.mode = second.mode = MCUSpecificSettings::MCU;
    first.input_handle = {saved.front()};
    second.input_handle = {saved.back()};
    first.includeClaims(second);
    std::vector<libremidi::input_port> onlyB{saved.back()};
    CHECK(MCUPorts::resolve(first.input_handle, 0, onlyB, all) == -1);
    CHECK(MCUPorts::resolve(first.input_handle, 1, onlyB, all) == 0);
    for(int i = 0; i < 2; ++i)
      saved[i].container = live[i].container = std::string{"usb-"} + std::to_string(i);
    CHECK(MCUPorts::resolve(saved, 0, live, all) == 0);
    CHECK(MCUPorts::resolve(saved, 1, live, all) == 1);
    auto exchanged = saved;
    std::swap(exchanged[0].port, exchanged[1].port);
    CHECK(MCUPorts::resolve(saved, 0, exchanged, all) == 0);
    CHECK(MCUPorts::resolve(saved, 1, exchanged, all) == 1);
    std::swap(exchanged[0], exchanged[1]);
    CHECK(MCUPorts::resolve(saved, 0, exchanged, all) == 1);
    CHECK(MCUPorts::resolve(saved, 1, exchanged, all) == 0);
    live.erase(live.begin());
    CHECK(MCUPorts::resolve(saved, 0, live, all) == -1);
    CHECK(MCUPorts::resolve(saved, 1, live, all) == 0);
    live[0].port = 20;
    CHECK(MCUPorts::resolve(saved, 0, live, all) == -1);
    CHECK(MCUPorts::resolve(saved, 1, live, all) == 0);
    CHECK_FALSE(MCUPorts::sameEndpoint(saved[0], live[0]));
  }
}

TEST_CASE("MCU finds its only controller on another USB socket", "[mididevice]")
{
  using namespace Protocols;
  const auto all = [](int) { return true; };
  const auto unit = [](int port, auto container, const char* serial) {
    libremidi::input_port p;
    p.api = libremidi::API::ALSA_SEQ;
    p.port = port;
    p.container = container;
    p.serial = serial;
    p.device_name = "BCF2000";
    p.port_name = "BCF2000 MIDI 1";
    return p;
  };
  using Ports = std::vector<libremidi::input_port>;
  for(const char* serial : {"", "BEHRINGER_BCF2000"})
  {
    CAPTURE(serial);
    const auto at = [&](int port, const char* path) {
      return unit(port, std::string{path}, serial);
    };
    const Ports one{at(20, "usb-0")};
    // Whether or not the client number is the saved one.
    CHECK(MCUPorts::resolve(one, 0, Ports{at(20, "usb-5")}, all) == 0);
    CHECK(MCUPorts::resolve(one, 0, Ports{at(28, "usb-5")}, all) == 0);
    // The path chooses between two units; without it there is no way to know.
    CHECK(MCUPorts::resolve(one, 0, Ports{at(20, "usb-5"), at(24, "usb-0")}, all) == 1);
    CHECK(MCUPorts::resolve(one, 0, Ports{at(20, "usb-5"), at(24, "usb-6")}, all) == -1);
    // It could be the unit of another row or device.
    const Ports two{at(20, "usb-0"), at(24, "usb-1")};
    CHECK(MCUPorts::resolve(two, 0, Ports{at(20, "usb-5")}, all) == -1);
    CHECK(MCUPorts::resolve(two, 1, Ports{at(20, "usb-5")}, all) == -1);
    CHECK(MCUPorts::resolve(two, 0, Ports{at(20, "usb-5"), at(24, "usb-1")}, all) == -1);
    CHECK(MCUPorts::resolve(two, 1, Ports{at(20, "usb-5"), at(24, "usb-1")}, all) == 1);
    // A build without udev knows neither the path nor the serial.
    CHECK(MCUPorts::resolve(one, 0, Ports{unit(28, std::string{}, "")}, all) == 0);
    auto other = at(20, "usb-5");
    other.port_name = "BCF2000 MIDI 2";
    CHECK(MCUPorts::resolve(one, 0, Ports{other}, all) == -1);
  }
  // Serials that differ are still different units.
  const Ports numbered{unit(20, std::string{"usb-0"}, "A1")};
  CHECK(MCUPorts::resolve(numbered, 0, Ports{unit(20, std::string{"usb-0"}, "B2")}, all) == -1);
  CHECK(MCUPorts::resolve(numbered, 0, Ports{unit(28, std::string{"usb-5"}, "A1")}, all) == 0);
  // CoreMIDI: the location is a number and there is no serial.
  const Ports mac{unit(20, std::uint64_t{0x14100000}, "")};
  CHECK(MCUPorts::resolve(mac, 0, Ports{unit(28, std::uint64_t{0x14200000}, "")}, all) == 0);
}

#if defined(LIBREMIDI_ALSA) && LIBREMIDI_ALSA_HAS_RAMWIDI
TEST_CASE("MCU keeps the RawMIDI cable behind a VirMIDI Sequencer label", "[mididevice]")
{
  libremidi::input_port saved, live;
  saved.api = live.api = libremidi::API::ALSA_RAW;
  saved.port = libremidi::raw_to_port_handle({3, 1, 0});
  saved.device_name = "Virtual Raw MIDI 3-1";
  saved.port_name = "VirMIDI 3-1";
  live.device_name = "Virtual Raw MIDI";
  live.port = libremidi::raw_to_port_handle({3, 1, 0});
  CHECK(Protocols::MCUPorts::matches(saved, live));
  live.port = libremidi::raw_to_port_handle({4, 1, 0});
  CHECK(Protocols::MCUPorts::matches(saved, live));
  live.port = libremidi::raw_to_port_handle({3, 1, 1});
  CHECK_FALSE(Protocols::MCUPorts::matches(saved, live));
  live.port = saved.port;
  live.device_name = "Unrelated interface";
  CHECK_FALSE(Protocols::MCUPorts::matches(saved, live));
}
#endif
