// The process picker: what the library lists, found by typing, chosen with
// the keyboard alone, with a preset.

#include <Process/ApplicationPlugin.hpp>
#include <Process/ProcessList.hpp>

#include <Automation/AutomationModel.hpp>

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QToolButton>
#include <QEventLoop>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QScreen>
#include <QSettings>
#include <QTreeView>
#include <QTreeWidget>

#include <ossia/detail/algorithms.hpp>

#include <Library/ProcessEntry.hpp>
#include <Library/ProcessPicker.hpp>
#include <Library/ProcessesItemModel.hpp>
#include <Library/RecursiveFilterProxy.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#include <algorithm>
#include <array>
#include <optional>

namespace
{
const auto automation = Metadata<ConcreteKey_k, Automation::ProcessModel>::get();

QString nameOf(const score::GUIApplicationContext& ctx, const UuidKey<Process::ProcessModel>& k)
{
  return ctx.interfaces<Process::ProcessFactoryList>().get(k)->prettyName();
}

void press(QWidget* w, int key, const QString& text = {})
{
  QKeyEvent ev{QEvent::KeyPress, key, Qt::NoModifier, text};
  QApplication::sendEvent(w, &ev);
}

void type(QWidget* w, const QString& text)
{
  for(QChar c : text)
    press(w, c == ' ' ? int(Qt::Key_Space) : int(c.toUpper().unicode()), QString{c});
}

struct Picker
{
  explicit Picker(
      const score::GUIApplicationContext& ctx, const Library::ProcessesItemModel& lib,
      Process::ProcessFlags flags = Process::ProcessFlags::SupportsTemporal,
      Library::PickerOptions options = {})
  {
    picker = new Library::ProcessPicker{
        ctx, lib, flags, [this](const Library::PickedProcess& p) { got = p; }, nullptr,
        std::move(options)};
    search = picker->findChild<QLineEdit*>();
    categories = picker->findChild<QTreeWidget*>();
    // The processes: the tree view that is not the categories' tree widget
    for(auto view : picker->findChildren<QTreeView*>())
      if(!qobject_cast<QTreeWidget*>(view))
        processes = view;
    presets = picker->findChild<QListWidget*>();
  }
  ~Picker() { delete picker.data(); }

  QPointer<Library::ProcessPicker> picker;
  QLineEdit* search{};
  QTreeWidget* categories{};
  QTreeView* processes{};
  QListWidget* presets{};
  std::optional<Library::PickedProcess> got;
};
}

TEST_CASE("Typing finds a process in any category, the best match first", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    const QString name = nameOf(ctx, automation);

    Picker p{ctx, lib};
    p.picker->setSearch(name);
    REQUIRE_FALSE(p.picker->processes().isEmpty());
    CHECK(p.picker->processes().front() == name);

    // Part of a word, any case
    p.picker->setSearch(name.mid(1, 4).toUpper());
    CHECK(p.picker->processes().contains(name));

    p.picker->setSearch("zzqqxxnotaprocess");
    CHECK(p.picker->processes().isEmpty());

    p.picker->setSearch(name);
    REQUIRE(p.picker->accept());
    REQUIRE(p.got);
    CHECK(p.got->key == automation);
    CHECK_FALSE(p.got->preset);
  });
}

TEST_CASE("The picker offers only what can go where it was opened", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    // A process for the timeline that cannot go in a state
    const Process::ProcessModelFactory* temporalOnly{};
    for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
    {
      const auto fl = f.flags();
      if((fl & Process::ProcessFlags::SupportsTemporal)
         && !(fl & Process::ProcessFlags::SupportsState)
         && !(fl & Process::ProcessFlags::Deprecated))
      {
        temporalOnly = &f;
        break;
      }
    }
    REQUIRE(temporalOnly);

    Picker inTimeline{ctx, lib, Process::ProcessFlags::SupportsTemporal};
    inTimeline.picker->setSearch(temporalOnly->prettyName());
    CHECK(inTimeline.picker->processes().contains(temporalOnly->prettyName()));

    Picker inState{ctx, lib, Process::ProcessFlags::SupportsState};
    inState.picker->setSearch(temporalOnly->prettyName());
    CHECK_FALSE(inState.picker->processes().contains(temporalOnly->prettyName()));
  });
}

TEST_CASE("The keyboard alone picks a process and one of its presets", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    // Scanning the library starts its presets over: added after
    Library::ProcessesItemModel lib{ctx, nullptr};
    auto& plugin = ctx.applicationPlugin<Process::ApplicationPlugin>();
    {
      Process::Preset preset;
      preset.name = "Zebra sweep";
      preset.key = {automation, {}};
      plugin.addPreset(std::move(preset));
    }
    const QString name = nameOf(ctx, automation);

    SECTION("A preset found by its name")
    {
      Picker p{ctx, lib};
      type(p.search, "zebra sw");
      REQUIRE_FALSE(p.picker->processes().isEmpty());
      CHECK(p.picker->processes().front() == name + " / Zebra sweep");
      CHECK(p.presets->currentItem()->text() == "Zebra sweep");

      press(p.search, Qt::Key_Return);
      REQUIRE(p.got);
      CHECK(p.got->key == automation);
      REQUIRE(p.got->preset);
      CHECK(p.got->preset->name == "Zebra sweep");
    }

    SECTION("A process, then Right to its presets")
    {
      Picker p{ctx, lib};
      type(p.search, name);
      CHECK(p.picker->presets() == (QStringList{"Default", "Zebra sweep"}));
      CHECK(p.presets->currentRow() == 0);

      press(p.search, Qt::Key_Right);
      press(p.presets, Qt::Key_Down);
      press(p.presets, Qt::Key_Return);
      REQUIRE(p.got);
      CHECK(p.got->key == automation);
      REQUIRE(p.got->preset);
      CHECK(p.got->preset->name == "Zebra sweep");
    }

    SECTION("Typing in a list goes on in the search")
    {
      Picker p{ctx, lib};
      type(p.processes, name);
      CHECK(p.search->text() == name);
      CHECK(p.picker->processes().front() == name);
    }

    SECTION("Escape closes it without a choice")
    {
      Picker p{ctx, lib};
      type(p.search, name);
      press(p.search, Qt::Key_Escape);
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      CHECK_FALSE(p.got);
      CHECK_FALSE(p.picker);
    }

    for(int i = int(plugin.presets.size()) - 1; i >= 0; i--)
      if(plugin.presets[i].name == "Zebra sweep")
        plugin.removePreset(i);
  });
}

TEST_CASE(
    "What suits best is listed first, and searched as the rest", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    const auto suits = [](const Process::Descriptor& d) {
      const auto has = [](const auto& ports) {
        return ports && ossia::contains(*ports, Process::PortType::Audio);
      };
      return has(d.inlets) ? has(d.outlets) ? 2 : 1 : 0;
    };
    // A scanned entry is named after the file, not its factory.
    const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    const auto audio = ossia::find_if(factories, [&](const auto& f) {
      return (f.flags() & Process::ProcessFlags::SupportsTemporal)
             && !(f.flags() & Process::ProcessFlags::Deprecated)
             && suits(f.descriptor({})) == 2;
    });
    REQUIRE(audio != factories.end());
    Library::ProcessData file;
    file.key = audio->concreteKey();
    file.prettyName = "Picker audio file";
    file.customData = "/a/file";
    lib.rootNode().emplace_back(std::move(file), &lib.rootNode());
    Library::PickerOptions options;
    options.first = suits;
    Picker plain{ctx, lib};
    Picker p{ctx, lib, Process::ProcessFlags::SupportsTemporal, options};

    // All of them, in the same order within each group
    CHECK(p.categories->currentItem()->text(0) == "All");
    plain.categories->setCurrentItem(plain.categories->topLevelItem(0));
    const auto usual = plain.picker->processes();
    const auto listed = p.picker->processes();
    REQUIRE(usual.size() == listed.size());
    CHECK(usual != listed);
    // In library order, keep every entry, including homonyms and files
    // whose display names differ from the name of their kind.
    std::array<QStringList, 3> suited;
    QStringList expected;
    const auto visit = [&](auto& self, const Library::ProcessNode& parent) -> void {
      for(const auto& child : parent)
      {
        if(const auto* f = factories.get(child.key))
        {
          const auto flags = f->flags();
          if((flags & Process::ProcessFlags::SupportsTemporal)
             && !(flags & Process::ProcessFlags::Deprecated))
          {
            expected << child.prettyName;
            suited[suits(f->descriptor({}))] << child.prettyName;
          }
        }
        self(self, child);
      }
    };
    visit(visit, lib.rootNode());
    CHECK(usual == expected);
    CHECK(suited[2].contains("Picker audio file"));
    CHECK_FALSE(suited[1].empty());
    CHECK(listed == suited[2] + suited[1] + suited[0]);

    for(auto picker : {&plain, &p})
      picker->picker->setSearch("a");
    CHECK(plain.picker->processes() == p.picker->processes());
  });
}

TEST_CASE("What is not a process is listed before them", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    int chosen = 0;
    Library::PickerOptions options;
    options.first = [](const Process::Descriptor&) { return 0; };
    options.other = Library::OtherChoice{"Sound file...", {}, [&] { chosen++; }};
    Picker p{ctx, lib, Process::ProcessFlags::SupportsTemporal, options};
    CHECK(p.categories->currentItem()->text(0) == "All");
    REQUIRE(p.picker->processes().size() > 1);
    CHECK(p.picker->processes().front() == "Sound file...");
    CHECK(p.picker->processes().count("Sound file...") == 1);
    CHECK(p.picker->presets().isEmpty());

    p.picker->setSearch(nameOf(ctx, automation));
    CHECK_FALSE(p.picker->processes().contains("Sound file..."));
    p.picker->setSearch("sound fi");
    CHECK(p.picker->processes().front() == "Sound file...");
    p.picker->setSearch({});
    CHECK(p.picker->processes().front() == "Sound file...");
    press(p.search, Qt::Key_Return);
    CHECK(chosen == 1);
    CHECK_FALSE(p.got);
  });
}

TEST_CASE("The last ones picked open the list only when they suit", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    const QString name = nameOf(ctx, automation);
    {
      Picker p{ctx, lib};
      p.picker->setSearch(name);
      REQUIRE(p.picker->accept());
    }
    const auto opensOn = [&](std::function<int(const Process::Descriptor&)> first) {
      Library::PickerOptions options;
      options.first = std::move(first);
      Picker p{ctx, lib, Process::ProcessFlags::SupportsTemporal, options};
      CHECK(p.picker->categories().front() == "Recent");
      return p.categories->currentItem()->text(0);
    };
    const auto suits = [&](bool automations) {
      return [=](const Process::Descriptor& d) {
        return (d.prettyName == name) == automations ? 2 : 1;
      };
    };
    CHECK(opensOn(suits(true)) == "Recent");
    CHECK(opensOn(suits(false)) == "All");
    CHECK(opensOn({}) == "Recent");
  });
}

TEST_CASE("The categories list what the library has, and what was picked last", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    const QString name = nameOf(ctx, automation);
    {
      Picker p{ctx, lib};
      CHECK(p.picker->categories().front() == "All");
      CHECK_FALSE(p.picker->categories().contains("Recent"));
      // Snippets are no process
      CHECK_FALSE(p.picker->categories().contains("Snippets"));
      p.picker->setSearch(name);
      REQUIRE(p.picker->accept());
    }
    {
      Picker p{ctx, lib};
      CHECK(p.picker->categories().front() == "Recent");
      // Opens on them, the search empty
      CHECK(p.picker->processes() == QStringList{name});

      // Down in the categories shows another one's processes
      press(p.categories, Qt::Key_Down);
      CHECK(p.picker->processes().size() > 1);
    }
  });
}

TEST_CASE("From a port, only the processes that can be cabled to it", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    // A process that says it has no audio inlet, and one that has one
    const Process::ProcessModelFactory* without{};
    const Process::ProcessModelFactory* with{};
    for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
    {
      const auto fl = f.flags();
      if(!(fl & Process::ProcessFlags::SupportsTemporal)
         || (fl & Process::ProcessFlags::Deprecated))
        continue;
      const auto d = f.descriptor({});
      if(!d.inlets)
        continue;
      const bool audio = std::find(d.inlets->begin(), d.inlets->end(), Process::PortType::Audio)
                         != d.inlets->end();
      if(audio && !with)
        with = &f;
      if(!audio && !without)
        without = &f;
    }
    REQUIRE(without);

    Library::ProcessPicker picker{
        ctx, lib, Process::ProcessFlags::SupportsTemporal, {}, nullptr,
        Library::PickerOptions{Library::PortFilter{Process::PortType::Audio, true}}};
    picker.setSearch(without->prettyName());
    CHECK_FALSE(picker.processes().contains(without->prettyName()));
    REQUIRE(with);
    picker.setSearch(with->prettyName());
    CHECK(picker.processes().contains(with->prettyName()));

    // The tag saying so takes the filter away: everything is offered again
    auto clear = picker.findChild<QToolButton*>("ProcessPickerChipClear");
    REQUIRE(clear);
    clear->click();
    CHECK(clear->parentWidget()->isHidden());
    picker.setSearch(without->prettyName());
    CHECK(picker.processes().contains(without->prettyName()));
  });
}

TEST_CASE("The picker offers what makes its outlets on demand", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    int found = 0;
    for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
    {
      const auto d = f.descriptor({});
      if(d.outletsOnDemand.empty())
        continue;
      found++;
      REQUIRE(d.outlets);
      using enum Process::PortType;
      for(auto t : {Audio, Midi, Message, Texture, Geometry})
      {
        Picker p{
            ctx, lib, Process::ProcessFlags::SupportsTemporal,
            Library::PickerOptions{Library::PortFilter{t, false}}};
        p.picker->setSearch(f.prettyName());
        CAPTURE(f.prettyName().toStdString(), int(t));
        CHECK(
            p.picker->processes().contains(f.prettyName())
            == (ossia::contains(*d.outlets, t)
                || ossia::contains(d.outletsOnDemand, t)));
      }
    }
    CHECK(found > 0);
  });
}

TEST_CASE("a replacement offers the processes with every port it keeps", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    // Which inlets and outlets kinds say they have, among those that say so
    const auto has = [](const auto& l, Process::PortType t) {
      return l && std::find(l->begin(), l->end(), t) != l->end();
    };
    const Process::ProcessModelFactory* both{};    // audio in and out
    const Process::ProcessModelFactory* inOnly{};  // audio in, no audio out
    for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
    {
      const auto fl = f.flags();
      if(!(fl & Process::ProcessFlags::SupportsTemporal)
         || (fl & Process::ProcessFlags::Deprecated))
        continue;
      const auto d = f.descriptor({});
      if(!d.inlets || !d.outlets)
        continue;
      const bool in = has(d.inlets, Process::PortType::Audio);
      const bool out = has(d.outlets, Process::PortType::Audio);
      if(in && out && !both)
        both = &f;
      if(in && !out && !inOnly)
        inOnly = &f;
    }
    REQUIRE(both);
    REQUIRE(inOnly);

    Library::PickerOptions options;
    options.requiredPorts = {
        {Process::PortType::Audio, true}, {Process::PortType::Audio, false}};
    Library::ProcessPicker picker{
        ctx, lib, Process::ProcessFlags::SupportsTemporal, {}, nullptr, options};
    CHECK(picker.processes().contains(both->prettyName()));
    CHECK_FALSE(picker.processes().contains(inOnly->prettyName()));
    picker.setSearch(both->prettyName());
    CHECK(picker.processes().contains(both->prettyName()));
    // An inlet of the kind is not enough: the outlet is required too
    picker.setSearch(inOnly->prettyName());
    CHECK_FALSE(picker.processes().contains(inOnly->prettyName()));

    // Its tag takes the requirement away
    auto clear = picker.findChild<QToolButton*>("ProcessPickerChipClear");
    REQUIRE(clear);
    clear->click();
    CHECK(clear->parentWidget()->isHidden());
    picker.setSearch(inOnly->prettyName());
    CHECK(picker.processes().contains(inOnly->prettyName()));
  });
}

TEST_CASE("a replacement keeps the cables of the first ports only if they are of the kind", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    // Audio in first, and audio in after something else
    const Process::ProcessModelFactory* first{};
    const Process::ProcessModelFactory* later{};
    for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
    {
      const auto fl = f.flags();
      if(!(fl & Process::ProcessFlags::SupportsTemporal)
         || (fl & Process::ProcessFlags::Deprecated))
        continue;
      const auto d = f.descriptor({});
      if(!d.inlets || d.inlets->empty())
        continue;
      const auto& in = *d.inlets;
      if(in.front() == Process::PortType::Audio && !first)
        first = &f;
      if(in.front() != Process::PortType::Audio
         && std::find(in.begin(), in.end(), Process::PortType::Audio) != in.end()
         && !later)
        later = &f;
    }
    REQUIRE(first);

    Library::PickerOptions options;
    options.requiredPorts = {{Process::PortType::Audio, true, true}};
    Library::ProcessPicker picker{
        ctx, lib, Process::ProcessFlags::SupportsTemporal, {}, nullptr, options};
    picker.setSearch(first->prettyName());
    CHECK(picker.processes().contains(first->prettyName()));
    if(later)
    {
      INFO(later->prettyName().toStdString());
      picker.setSearch(later->prettyName());
      CHECK_FALSE(picker.processes().contains(later->prettyName()));
    }
  });
}

namespace
{
//! A preset of the automation, as the library has them
void addPreset(Process::ApplicationPlugin& plugin, const QString& name)
{
  Process::Preset preset;
  preset.name = name;
  preset.key = {automation, {}};
  preset.path = "/presets/" + name + ".scp";
  plugin.addPreset(std::move(preset));
}

//! Lets queued work (zero timers) run
void settle()
{
  QEventLoop loop;
  QTimer::singleShot(20, &loop, &QEventLoop::quit);
  loop.exec();
}

void removePresets(Process::ApplicationPlugin& plugin)
{
  for(int i = int(plugin.presets.size()) - 1; i >= 0; i--)
    if(plugin.presets[i].key.key == automation)
      plugin.removePreset(i);
}
}

TEST_CASE(
    "Presets coming while the picker is open keep the one chosen, the list shown "
    "again once",
    "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    auto& plugin = ctx.applicationPlugin<Process::ApplicationPlugin>();
    addPreset(plugin, "Middle");
    addPreset(plugin, "Zebra");

    Picker p{ctx, lib};
    p.picker->setSearch(nameOf(ctx, automation));
    const auto shown = p.picker->presets();
    REQUIRE(shown.size() == 3);
    REQUIRE(shown.front() == "Default");
    p.presets->setCurrentRow(shown.indexOf("Zebra"));

    // Many come, some of them before it in the list: indices move
    for(const char* name : {"Alpha", "Beta", "Gamma"})
      addPreset(plugin, name);
    int searches = 0;
    QObject::connect(p.processes->model(), &QAbstractItemModel::modelReset, [&] { searches++; });
    settle();
    CHECK(p.picker->presets().size() == 6);
    CHECK(searches == 1);
    CHECK(p.presets->currentItem()->text() == "Zebra");

    REQUIRE(p.picker->accept());
    REQUIRE(p.got);
    REQUIRE(p.got->preset);
    CHECK(p.got->preset->name == "Zebra");
    removePresets(plugin);
  });
}

TEST_CASE("Presets cleared while the picker is open are no longer offered", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    auto& plugin = ctx.applicationPlugin<Process::ApplicationPlugin>();
    addPreset(plugin, "Zebra");

    Picker p{ctx, lib};
    p.picker->setSearch(nameOf(ctx, automation));
    p.presets->setCurrentRow(1);
    plugin.clearPresets();
    settle();
    CHECK(p.picker->presets() == QStringList{"Default"});
    REQUIRE(p.picker->accept());
    REQUIRE(p.got);
    CHECK_FALSE(p.got->preset);
  });
}

TEST_CASE("Where no preset can be loaded, the picker offers none", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    auto& plugin = ctx.applicationPlugin<Process::ApplicationPlugin>();
    addPreset(plugin, "Zebra");

    Picker p{ctx, lib, Process::ProcessFlags::SupportsTemporal, {{}, false}};
    CHECK(p.presets->isHidden());
    p.picker->setSearch("Zebra");
    for(const auto& name : p.picker->processes())
      CHECK_FALSE(name.contains("Zebra"));
    p.picker->setSearch(nameOf(ctx, automation));
    REQUIRE(p.picker->accept());
    REQUIRE(p.got);
    CHECK_FALSE(p.got->preset);
    removePresets(plugin);
  });
}

TEST_CASE(
    "The picker keeps its own keys from the application's shortcuts, not the "
    "others",
    "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    Picker p{ctx, lib};
    const auto overridden = [&](int key, Qt::KeyboardModifiers mods) {
      QKeyEvent ev{QEvent::ShortcutOverride, key, mods};
      ev.ignore();
      QApplication::sendEvent(p.search, &ev);
      return ev.isAccepted();
    };
    CHECK(overridden(Qt::Key_Space, Qt::NoModifier));
    CHECK(overridden(Qt::Key_Escape, Qt::NoModifier));
    CHECK(overridden(Qt::Key_Up, Qt::NoModifier));
    // Save, Quit: still the application's. Undo is the field's own.
    CHECK_FALSE(overridden(Qt::Key_S, Qt::ControlModifier));
    CHECK_FALSE(overridden(Qt::Key_Q, Qt::ControlModifier));
  });
}

TEST_CASE(
    "A picker lists the library as it is when opened, while one open keeps its own",
    "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    lib.flushPending();
    Picker before{ctx, lib};
    before.picker->setSearch("Kick from the scan");
    CHECK(before.picker->processes().isEmpty());

    // A file of a process found by a scan, as the library publishes them
    Library::ProcessEntry e;
    e.rootKey = automation;
    e.node = Library::StagedNode{
        {{automation, "Kick from the scan", "/a/file"}, {}}, {}};
    lib.publish(std::move(e));
    lib.flushPending();

    Picker after{ctx, lib};
    after.picker->setSearch("Kick from the scan");
    CHECK(after.picker->processes() == QStringList{"Kick from the scan"});
    before.picker->setSearch("Kick from");
    CHECK(before.picker->processes().isEmpty());
  });
}

TEST_CASE(
    "A category lists its own processes first, then those of its folders under "
    "their names, as the library panel has them",
    "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    // PickerTest: a process, a process with an entry of its own, a folder
    auto& root = lib.rootNode();
    const auto node = [](const QString& name, const QString& data, bool process) {
      Library::ProcessData d;
      if(process)
        d.key = automation;
      d.prettyName = name;
      d.customData = data;
      return d;
    };
    auto& cat = root.emplace_back(node("PickerTest", {}, false), &root);
    cat.emplace_back(node("Alone", "alone", true), &cat);
    auto& host = cat.emplace_back(node("Host", "host", true), &cat);
    host.emplace_back(node("Own entry", "own", true), &host);
    auto& sub = cat.emplace_back(node("Sub", {}, false), &cat);
    sub.emplace_back(node("Deeper", "deeper", true), &sub);

    Picker p{ctx, lib};
    QTreeWidgetItem* item{};
    for(int i = 0; i < p.categories->topLevelItemCount(); i++)
      if(p.categories->topLevelItem(i)->text(0) == "PickerTest")
        item = p.categories->topLevelItem(i);
    REQUIRE(item);

    // The process with entries is a folder too, as in the panel
    QStringList folders;
    for(int i = 0; i < item->childCount(); i++)
      folders.push_back(item->child(i)->text(0));
    CHECK(folders == (QStringList{"Host", "Sub"}));

    p.categories->setCurrentItem(item);
    QStringList shown;
    auto* model = p.processes->model();
    for(int r = 0; r < model->rowCount(); r++)
      shown.push_back(model->index(r, 0).data().toString());
    CHECK(shown == (QStringList{"Alone", "Host", "Host", "Own entry", "Sub", "Deeper"}));
    CHECK(p.picker->processes() == (QStringList{"Alone", "Host", "Own entry", "Deeper"}));

    // The headings are passed over by the keys, and cannot be chosen
    CHECK(p.processes->currentIndex().row() == 0);
    CHECK_FALSE(model->flags(model->index(1, 0)) & Qt::ItemIsSelectable);
    p.processes->setFocus();
    press(p.processes, Qt::Key_Down);
    CHECK(p.processes->currentIndex().row() == 2);
    REQUIRE(p.picker->accept());
    REQUIRE(p.got);
    CHECK(p.got->customData == "host");

    // The process's folder: the process, then its entries
    Picker q{ctx, lib};
    for(int i = 0; i < q.categories->topLevelItemCount(); i++)
      if(q.categories->topLevelItem(i)->text(0) == "PickerTest")
        q.categories->setCurrentItem(q.categories->topLevelItem(i)->child(0));
    CHECK(q.picker->processes() == (QStringList{"Host", "Own entry"}));
  });
}

TEST_CASE(
    "The picker is moved by dragging it, and found processes say where they are",
    "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    Picker p{ctx, lib};

    // Entries of the same name differ by where they are: all of it is shown
    const QString name = nameOf(ctx, automation);
    p.picker->setSearch(name);
    REQUIRE_FALSE(p.picker->processes().isEmpty());
    const auto first = p.processes->model()->index(0, 0);
    const QString where = first.data(Qt::UserRole + 10).toString();
    CHECK_FALSE(where.isEmpty());
    CHECK(first.data(Qt::ToolTipRole).toString() == where + " / " + name);

    // A pop-up is no window of the window manager: it moves itself
    p.picker->move(100, 100);
    const QPointF grab{5, 5};
    const auto send = [&](QEvent::Type t, QPointF global, Qt::MouseButtons buttons) {
      QMouseEvent ev{t, grab, global, Qt::LeftButton, buttons, Qt::NoModifier};
      QApplication::sendEvent(p.picker, &ev);
    };
    send(QEvent::MouseButtonPress, QPointF{105, 105}, Qt::LeftButton);
    send(QEvent::MouseMove, QPointF{145, 125}, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, QPointF{145, 125}, Qt::NoButton);
    CHECK(p.picker->pos() == QPoint{140, 120});
    // Moving afterwards does nothing
    send(QEvent::MouseMove, QPointF{300, 300}, Qt::NoButton);
    CHECK(p.picker->pos() == QPoint{140, 120});
  });
}

TEST_CASE("A left click outside the picker closes it, inside drags it", "[library][picker][popup]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Library::ProcessesItemModel lib{ctx, nullptr};
    Picker p{ctx, lib};
    REQUIRE(p.picker->windowType() == Qt::Popup);
    p.picker->show();
    QApplication::processEvents();
    REQUIRE(p.picker->isVisible());
    const auto click = [&](QPoint at) {
      QMouseEvent ev{
          QEvent::MouseButtonPress, QPointF(at), p.picker->mapToGlobal(QPointF(at)),
          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
      QApplication::sendEvent(p.picker, &ev);
      QApplication::processEvents();
    };
    // On its background: still open
    click(QPoint{2, 2});
    CHECK(p.picker->isVisible());
    // Elsewhere: closed (and gone), nothing picked
    click(QPoint{-20, -20});
    CHECK((!p.picker || !p.picker->isVisible()));
    CHECK(!p.got);
  });
}

TEST_CASE("A malformed list of the last processes picked is left out", "[library][picker][recent]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings settings;
    const auto key = QStringLiteral("Library/RecentProcesses");
    const auto before = settings.value(key);
    settings.setValue(key, QStringList{QStringLiteral("not a key\nwhatever")});
    {
      Library::ProcessesItemModel lib{ctx, nullptr};
      Picker p{ctx, lib};
      CHECK(p.picker);
    }
    settings.setValue(key, before);
  });
}

TEST_CASE(
    "A search lists the processes of score named like it before plug-ins and files",
    "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    auto& root = lib.rootNode();
    // With data: what a plug-in or a file of the library is; without: a
    // process of score
    const auto node = [](const QString& name, const QString& data, bool process) {
      Library::ProcessData d;
      if(process)
        d.key = automation;
      d.prettyName = name;
      d.customData = data;
      return d;
    };
    auto& cat = root.emplace_back(node("PickerOrder", {}, false), &root);
    cat.emplace_back(node("Zzyzx", "plugin:zzyzx", true), &cat);
    cat.emplace_back(node("Zzyzx plus", "file.fs", true), &cat);
    cat.emplace_back(node("Dynamic Zzyzx", {}, true), &cat);
    cat.emplace_back(node("Bazzyzxer", {}, true), &cat);

    Picker p{ctx, lib};
    p.picker->setSearch("zzyzx");
    // Ours whose name has the word, then the others by how well they match:
    // the plug-in of that exact name, the file starting with it, and our
    // process that only has it inside a word
    CHECK(
        p.picker->processes()
        == (QStringList{"Dynamic Zzyzx", "Zzyzx", "Zzyzx plus", "Bazzyzxer"}));
  });
}

TEST_CASE("A process is found by what it is for", "[library][picker]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    Picker p{ctx, lib};
    const auto key = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("7a2b4c36-5a0e-4a8b-9f3e-3a1d9f0c6b55"));
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(key))
      SKIP("no note rack here");
    const auto rack = nameOf(ctx, key);
    for(auto word : {"drum", "pad", "MPC", "kit"})
    {
      INFO(word);
      p.picker->setSearch(word);
      const auto found = p.picker->processes();
      CHECK(found.mid(0, 3).contains(rack));
    }
  });
}

TEST_CASE("The picker fits in the screen", "[library][picker][popup]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const auto screen = QGuiApplication::primaryScreen()->availableGeometry();
    const QPointer<Library::ProcessPicker> picker = Library::ProcessPicker::open(
        ctx, Process::ProcessFlags::SupportsTemporal, screen.center(), [](auto&) {});
    REQUIRE(picker);
    QApplication::processEvents();
    const auto shown = picker->geometry();
    INFO(screen.width() << "x" << screen.height());
    INFO(shown.x() << " " << shown.y() << " " << shown.width() << "x" << shown.height());
    CHECK(shown.width() <= screen.width());
    CHECK(shown.height() <= screen.height());
    // The offscreen platform puts a frame of two pixels around the windows
    CHECK(screen.adjusted(0, 0, 2, 2).contains(shown));
    // As on half of the usual screens
    CHECK(picker->minimumSizeHint().width() <= 960);
    CHECK(picker->minimumSizeHint().height() <= 540);
    picker->resize(944, 540);
    QApplication::processEvents();
    const auto presets = picker->findChild<QListWidget*>();
    REQUIRE(presets);
    CHECK(presets->parentWidget()->width() >= 300);
    CHECK(picker->rect().contains(
        presets->mapTo(picker.data(), presets->rect().bottomRight())));
    delete picker.data();
  });
}

#if defined(SCORE_TEST_HAS_CLIPS)
TEST_CASE("Launcher is the clip launcher first", "[library][picker][search]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QSettings{}.remove("Library/RecentProcesses");
    Library::ProcessesItemModel lib{ctx, nullptr};
    Picker p{ctx, lib};
    p.picker->setSearch("launcher");
    const auto found = p.picker->processes();
    REQUIRE(found.contains("Clip launcher"));
    CHECK(found.front() == "Clip launcher");

    // The same in the library
    Library::ProcessFilterProxy proxy;
    proxy.setSourceModel(&lib);
    proxy.setPattern("launcher");
    CHECK(proxy.data(proxy.bestMatch()).toString() == "Clip launcher");
  });
}
#endif
