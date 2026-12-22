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
#include <score/serialization/JSONVisitor.hpp>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMimeData>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QStringList>
#include <QTreeView>
#include <QTreeWidget>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>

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
