// What a Messages process sends to every kind of address, seen where it
// arrives, against what a State sends for the same message.

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/Commands/Update/UpdateDeviceSettings.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <Audio/Settings/Model.hpp>
#if defined(SCORE_TEST_HAS_CLIPS)
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Track/TrackModel.hpp>
#endif
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Messages/MessagesModel.hpp>
#include <Protocols/OSC/OSCSpecificSettings.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/TimeSync/SetTrigger.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>

#include <core/command/CommandStack.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flat_map.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>
#include <ossia/network/domain/domain.hpp>

#include <QElapsedTimer>
#include <QUdpSocket>
#include <QtEndian>

#include <catch2/generators/catch_generators.hpp>
#include <libremidi/libremidi.hpp>
#include <ossia/network/context.hpp>
#include <ossia/protocols/midi/midi.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Stepper.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/Clock/DefaultClock.hpp>
#include <Execution/ExecutionController.hpp>
#include <Execution/Settings/ExecutorModel.hpp>

#include <condition_variable>
#include <mutex>

using namespace score::test;

namespace
{
using List = std::vector<ossia::value>;
constexpr int frames = 256;

State::AddressAccessor address(const QString& s)
{
  auto a = State::parseAddressAccessor(s);
  INFO(s.toStdString());
  REQUIRE(a);
  return *a;
}

//! "/address types arguments"
QString text(const QByteArray& packet)
{
  qsizetype at = 0;
  const auto string = [&] {
    const auto s = QByteArray{packet.constData() + at};
    at += (s.size() / 4 + 1) * 4;
    return QString::fromUtf8(s);
  };
  const auto word = [&] {
    REQUIRE(at + 4 <= packet.size());
    const auto w = qFromBigEndian<quint32>(packet.constData() + at);
    at += 4;
    return w;
  };
  QString res = string();
  const QString types = at < packet.size() ? string().mid(1) : QString{};
  res += ' ' + types;
  for(QChar t : types)
  {
    if(t == 'f')
      res += ' ' + QString::number(std::bit_cast<float>(word()), 'g', 4);
    else if(t == 'i')
      res += ' ' + QString::number(qint32(word()));
    else if(t == 's')
      res += ' ' + string();
  }
  return res;
}

struct Parameter
{
  QString name;
  ossia::value value;
  QString unit;
  ossia::domain domain;
  ossia::bounding_mode bounds{ossia::bounding_mode::FREE};
};

struct Sent
{
  int64_t tick;
  QString message;
  bool operator==(const Sent&) const = default;
};
std::ostream& operator<<(std::ostream& s, const Sent& m)
{
  return s << m.tick << ": " << m.message.toStdString();
}

struct Piece
{
  const score::GUIApplicationContext& app;
  score::Document* doc{};
  double rate{};
  QUdpSocket receiver;
  std::vector<Parameter> parameters;

  explicit Piece(const score::GUIApplicationContext& ctx)
      : app{ctx}
      , doc{new_document(ctx)}
      , rate(ctx.settings<Audio::Settings::Model>().getRate())
  {
    REQUIRE(receiver.bind(QHostAddress::LocalHost, 0));
  }

  const score::DocumentContext& ctx() const { return doc->context(); }
  Explorer::DeviceDocumentPlugin& devices() const
  {
    return ctx().plugin<Explorer::DeviceDocumentPlugin>();
  }
  TimeVal samples(double n) const { return Stepper::samples(n, rate); }

  template <typename T, typename... Args>
  void submit(Args&&... args)
  {
    CommandDispatcher<>{ctx().commandStack}.submit(new T{std::forward<Args>(args)...});
    process_events();
  }

  Device::DeviceSettings osc(const QString& name) const
  {
    for(auto& f : app.interfaces<Device::ProtocolFactoryList>())
      if(f.prettyName() == "OSC")
      {
        auto settings = f.defaultSettings();
        settings.name = name;
        QUdpSocket free;
        REQUIRE(free.bind(QHostAddress::LocalHost, 0));
        Protocols::OSCSpecificSettings osc;
        ossia::net::udp_configuration udp;
        udp.local = ossia::net::inbound_socket_configuration{"127.0.0.1", free.localPort()};
        udp.remote
            = ossia::net::outbound_socket_configuration{"127.0.0.1", receiver.localPort()};
        osc.configuration.transport = udp;
        settings.deviceSpecificSettings = QVariant::fromValue(osc);
        return settings;
      }
    FAIL("no OSC");
    return {};
  }

  const Device::Node* node(const QString& name) const
  {
    for(const auto& n : devices().rootNode())
      if(n.get<Device::DeviceSettings>().name == name)
        return &n;
    return nullptr;
  }

  void add(const QString& device, const Parameter& p)
  {
    auto* dev = node(device);
    REQUIRE(dev);
    Device::AddressSettings as;
    as.name = p.name;
    as.value = p.value;
    as.ioType = ossia::access_mode::BI;
    as.domain = p.domain;
    as.clipMode = p.bounds;
    if(!p.unit.isEmpty())
    {
      as.unit = State::Unit{ossia::parse_pretty_unit(p.unit.toStdString())};
      REQUIRE(as.unit.get());
    }
    devices().updateProxy.addAddress(Device::NodePath{*dev}, as, dev->childCount());
    process_events();
  }

  void load(const QString& name, std::vector<Parameter> all)
  {
    submit<Explorer::Command::LoadDevice>(devices(), Device::Node{osc(name), nullptr});
    all.push_back({"end", 0});
    for(const auto& p : all)
      add(name, p);
    parameters = std::move(all);
  }

  ossia::net::parameter_base* parameter(const QString& device, const QString& name) const
  {
    auto* dev = devices().list().findDevice(device);
    if(!dev || !dev->getDevice())
      return nullptr;
    auto* n = ossia::net::find_node(
        dev->getDevice()->get_root_node(), "/" + name.toStdString());
    return n ? n->get_parameter() : nullptr;
  }

  //! What arrived until now
  QStringList received(const QString& device)
  {
    static int count = 0;
    auto* end = parameter(device, "end");
    REQUIRE(end);
    const QString last = QStringLiteral("/end i %1").arg(++count);
    end->push_value(count);
    QStringList res;
    QElapsedTimer t;
    t.start();
    while(t.elapsed() < 2000)
    {
      if(!receiver.hasPendingDatagrams())
        receiver.waitForReadyRead(50);
      while(receiver.hasPendingDatagrams())
      {
        QByteArray d(receiver.pendingDatagramSize(), '\0');
        receiver.readDatagram(d.data(), d.size());
        if(const auto s = text(d); s == last)
          return res;
        else
          res << s;
      }
    }
    FAIL("nothing arrives");
    return res;
  }

  void reset(const QString& device)
  {
    for(const auto& p : parameters)
      if(auto* param = parameter(device, p.name))
        param->push_value(p.value);
    received(device);
  }

  Messages::ProcessModel& process()
  {
    auto* p = add_process(*doc, QStringLiteral("6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b"), {});
    REQUIRE(p);
    return *safe_cast<Messages::ProcessModel*>(p);
  }

  //! The same messages, in a process or in a State for each date
  void in_process(const std::vector<std::pair<double, State::Message>>& all)
  {
    Messages::DatedMessages dated;
    for(const auto& [sample, m] : all)
      dated.push_back({samples(sample), m, {}});
    auto& p = process();
    submit<Messages::EditMessages>(p, Messages::addMessages(p, dated));
  }
  void in_states(const std::vector<std::pair<double, State::Message>>& all)
  {
    auto& scenar = base_scenario(*doc);
    ossia::flat_map<double, State::MessageList> dates;
    for(const auto& [sample, m] : all)
      dates[sample].push_back(m);
    double y = 0.1;
    for(const auto& [sample, messages] : dates)
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx()};
      auto& start = m.createState(scenar, scenar.startEvent().id(), y);
      auto& itv = m.createIntervalAfter(scenar, start.id(), {samples(sample), y});
      m.addMessages(scenar.state(itv.endState()), messages);
      m.commit();
      y += 0.05;
    }
    process_events();
  }

#if defined(SCORE_TEST_HAS_CLIPS)
  //! In the start state of a clip for each date
  void in_clips(const std::vector<std::pair<double, State::Message>>& all)
  {
    auto* p = add_process(*doc, QStringLiteral("2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2"), {});
    REQUIRE(p);
    auto& track = *safe_cast<Clips::Track::Model*>(p);
    ossia::flat_map<double, State::MessageList> dates;
    for(const auto& [sample, m] : all)
      dates[sample].push_back(m);
    for(const auto& [sample, messages] : dates)
    {
      Clips::EditBuilder edit{ctx()};
      const auto id = edit.create(track, samples(sample), samples(5));
      submit<Clips::Command::AddClips>(edit.finish());
      submit<Scenario::Command::AddMessagesToState>(
          track.clips.at(id).clip().startState(), messages);
    }
  }

#endif
  void undo_to(int index)
  {
    while(doc->commandStack().currentIndex() > index)
      doc->commandStack().undo();
    process_events();
  }
  int index() const { return doc->commandStack().currentIndex(); }

  std::vector<Sent>
  play(const QString& device, int buffers, double from = 0., bool each = true)
  {
    reset(device);
    Stepper step{*doc, frames};
    Execution::DefaultClock{step.plug.context()}.prepareExecution(
        samples(from), *step.plug.baseScenario());
    std::vector<Sent> res;
    for(int i = 0; i < buffers; i++)
    {
      step.tick();
      if(each || i == buffers - 1)
        for(const auto& s : received(device))
          res.push_back({i, s});
    }
    return res;
  }
};

const std::vector<Parameter>& all_parameters()
{
  static const std::vector<Parameter> all{
      {"float", 0.f},
      {"int", 0},
      {"bool", false},
      {"string", std::string{}},
      {"impulse", ossia::impulse{}},
      {"list", List{}},
      {"nested", List{List{1, 2, 3}, List{4, 5, 6}}},
      {"vec2", ossia::vec2f{}},
      {"vec3", ossia::vec3f{}},
      {"vec4", ossia::vec4f{}},
      {"map", ossia::value_map_type{}},
      {"argb", ossia::vec4f{1.f, 0.f, 0.f, 0.f}, "color.argb"},
      {"rgb", ossia::vec3f{}, "color.rgb"},
      {"quat", ossia::vec4f{0.f, 0.f, 0.f, 1.f}, "orientation.quaternion"},
      {"euler", ossia::vec3f{}, "orientation.euler"},
      {"gain", 0.f, "gain.linear"},
      {"clip", 0.f, {}, ossia::make_domain(0.f, 1.f), ossia::bounding_mode::CLIP},
      {"wrap", 0.f, {}, ossia::make_domain(0.f, 1.f), ossia::bounding_mode::WRAP},
      {"fold", 0.f, {}, ossia::make_domain(0.f, 1.f), ossia::bounding_mode::FOLD},
      {"low", 0.f, {}, ossia::make_domain(0.f, 1.f), ossia::bounding_mode::CLAMP_LOW},
      {"high", 0.f, {}, ossia::make_domain(0.f, 1.f), ossia::bounding_mode::CLAMP_HIGH},
      {"clip3", ossia::vec3f{}, {}, ossia::make_domain(0.f, 1.f), ossia::bounding_mode::CLIP},
      {"voice.1", 0.f},
      {"voice.2", 0.f},
  };
  return all;
}

struct Case
{
  QString address;
  ossia::value value;
  //! What the receiver gets
  QString arrives;
};
}

TEST_CASE("A message arrives as the same message of a State does", "[messages][addresses]")
{
  const std::vector<Case> cases{
      {"dev:/float", 0.25f, "/float f 0.25"},
      {"dev:/float", 3, "/float f 3"},
      {"dev:/int", 12, "/int i 12"},
      {"dev:/int", 2.75f, "/int i 2"},
      {"dev:/bool", true, "/bool i 1"},
      {"dev:/string", std::string{"a cue"}, "/string s a cue"},
      {"dev:/impulse", ossia::impulse{}, "/impulse "},
      {"dev:/list", List{1, 2.5f, std::string{"x"}, true}, "/list ifsi 1 2.5 x 1"},
      {"dev:/vec2", ossia::vec2f{1.f, 2.f}, "/vec2 ff 1 2"},
      {"dev:/vec3", ossia::vec3f{1.f, 2.f, 3.f}, "/vec3 fff 1 2 3"},
      {"dev:/vec4", ossia::vec4f{1.f, 2.f, 3.f, 4.f}, "/vec4 ffff 1 2 3 4"},
      {"dev:/vec3", List{1.f, 2.f, 3.f}, "/vec3 fff 1 2 3"},
      {"dev:/map", ossia::value_map_type{{"k", 1}, {"l", 2.f}}, ""},
      {"dev:/vec3@[0]", 0.5f, "/vec3 fff 0.5 0 0"},
      {"dev:/vec4@[3]", 0.5f, "/vec4 ffff 0 0 0 0.5"},
      {"dev:/list@[2]", 7, "/list i 7"},
      {"dev:/nested@[1][2]", 9, "/nested iiiiii 1 2 3 4 5 9"},
      {"dev:/rgb@[color.rgb]", ossia::vec3f{0.1f, 0.2f, 0.3f}, "/rgb fff 0.1 0.2 0.3"},
      {"dev:/argb@[color.rgb]", ossia::vec3f{0.1f, 0.2f, 0.3f}, "/argb ffff 1 0.1 0.2 0.3"},
      {"dev:/argb@[color.hsv]", ossia::vec3f{0.f, 1.f, 1.f}, "/argb ffff 1 1 0 0"},
      {"dev:/rgb@[color.rgb.g]", 0.5f, "/rgb fff 0 0.5 0"},
      {"dev:/argb@[color.rgb.g]", 0.5f, "/argb ffff 1 0 0.5 0"},
      {"dev:/euler@[orientation.euler]", ossia::vec3f{10.f, 20.f, 30.f}, "/euler fff 10 20 30"},
      {"dev:/quat@[orientation.euler]", ossia::vec3f{90.f, 0.f, 0.f}, "/quat ffff 0 0 -0.7071 0.7071"},
      {"dev:/euler@[orientation.euler.y]", 45.f, "/euler fff 45 0 0"},
      {"dev:/gain@[gain.db]", 0.f, "/gain f 1"},
      {"dev:/gain@[gain.db]", -20.f, "/gain f 0.1"},
      {"dev:/clip", 2.f, "/clip f 1"},
      {"dev:/clip", -2.f, "/clip f 0"},
      {"dev:/wrap", 1.25f, "/wrap f 0.25"},
      {"dev:/fold", 1.25f, "/fold f 0.75"},
      {"dev:/low", -1.f, "/low f 0"},
      {"dev:/low", 2.f, "/low f 2"},
      {"dev:/high", 2.f, "/high f 1"},
      {"dev:/clip3@[1]", 2.f, "/clip3 fff 0 1 0"},
      {"dev:/voice.2", 0.5f, "/voice.2 f 0.5"},
      {"dev:/voice.*", 0.5f, ""},
      {"dev:/voice.{1,2}", 0.5f, ""},
      {"dev:/vec*", 0.5f, ""},
      {"dev:/nowhere", 0.5f, ""},
      {"nodevice:/float", 0.5f, ""},
  };
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece piece{ctx};
    piece.load("dev", all_parameters());
    for(const auto& c : cases)
    {
      CAPTURE(c.address.toStdString(), ossia::value_to_pretty_string(c.value));
      const auto start = piece.index();
      const State::Message message{address(c.address), c.value};
      const auto run = [&](auto put) {
        put();
        const auto res = piece.play("dev", 5);
        piece.undo_to(start);
        return res;
      };
      const auto process = run([&] { piece.in_process({{600., message}}); });
      const auto state = run([&] { piece.in_states({{600., message}}); });
      CHECK(process == state);
      std::vector<Sent> expected;
      if(!c.arrives.isEmpty())
        expected.push_back({2, c.arrives});
      CHECK(process == expected);
    }
  });
}

TEST_CASE(
    "Messages started in the middle, looping and reloaded send what States do",
    "[messages][addresses]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece piece{ctx};
    piece.load("dev", all_parameters());
    std::vector<std::pair<double, State::Message>> all;
    const auto at = [&](double sample, const char* a, ossia::value v) {
      all.push_back({sample, {address(a), std::move(v)}});
    };
    at(0., "dev:/float", 0.1f);
    at(255., "dev:/float", 0.2f);
    at(256.5, "dev:/float", 0.3f);
    at(257., "dev:/int", 1);
    at(700., "dev:/vec3@[0]", 1.f);
    at(900., "dev:/vec3@[2]", 3.f);
    at(1000., "dev:/argb@[color.rgb]", ossia::vec3f{0.1f, 0.2f, 0.3f});
    at(1300., "dev:/float", 0.4f);
    at(1300., "dev:/string", std::string{"cue"});
    at(1535., "dev:/int", 2);
    at(1537., "dev:/int", 3);
    const auto start = piece.index();

    std::vector<std::vector<Sent>> played[2];
    for(int i : {0, 1})
    {
      i ? piece.in_states(all) : piece.in_process(all);
      for(double from : {0., 256., 800., 1100., 1301., 1600.})
        played[i].push_back(piece.play("dev", 8, from));
      piece.undo_to(start);
    }
    // Before the first tick a State sends once what several messages wrote in
    // parts of an address, the process each of them: they end alike.
    const auto settled = [](const std::vector<Sent>& all) {
      ossia::flat_map<QString, QString> first;
      std::vector<Sent> res;
      for(const auto& m : all)
        if(m.tick == 0)
          first[m.message.section(' ', 0, 0)] = m.message;
      for(const auto& [name, m] : first)
        res.push_back({0, m});
      for(const auto& m : all)
        if(m.tick > 0)
          res.push_back(m);
      return res;
    };
    CHECK(played[0][0] == played[1][0]);
    for(std::size_t i = 1; i < played[0].size(); i++)
    {
      CAPTURE(i);
      CHECK(settled(played[0][i]) == settled(played[1][i]));
    }
    CHECK(played[0][0]
          == std::vector<Sent>{
              {0, "/float f 0.1"}, {0, "/float f 0.2"}, {1, "/float f 0.3"},
              {1, "/int i 1"}, {2, "/vec3 fff 1 0 0"}, {3, "/vec3 fff 1 0 3"},
              {3, "/argb ffff 1 0.1 0.2 0.3"}, {5, "/float f 0.4"},
              {5, "/string s cue"}, {5, "/int i 2"}, {6, "/int i 3"}});

    SECTION("loop")
    {
      std::vector<Sent> loops[2];
      for(int i : {0, 1})
      {
        i ? piece.in_states(all) : piece.in_process(all);
        for(auto& p : base_interval(*piece.doc).processes)
        {
          piece.submit<Process::SetLoopDuration>(p, piece.samples(1536.));
          piece.submit<Process::SetLoop>(p, true);
        }
        loops[i] = piece.play("dev", 18);
        piece.undo_to(start);
      }
      CHECK(loops[0] == loops[1]);
      std::vector<Sent> expected;
      for(int pass : {0, 1, 2})
        for(const auto& m : played[0][0])
          if(m.tick < 6)
            expected.push_back({m.tick + 6 * pass, m.message});
      CHECK(ossia::count_if(loops[0], [](auto& m) { return m.message == "/int i 2"; }) == 3);
      CHECK(ossia::none_of(loops[0], [](auto& m) { return m.message == "/int i 3"; }));
      std::vector<int64_t> cues;
      for(const auto& m : loops[0])
        if(m.message == "/string s cue")
          cues.push_back(m.tick);
      CHECK(cues == std::vector<int64_t>{5, 11, 17});
    }
    SECTION("reload")
    {
      piece.in_process(all);
      for(const bool json : {true, false})
      {
        auto* other = json ? reload_via_json(ctx, *piece.doc)
                           : reload_via_bytes(ctx, *piece.doc);
        REQUIRE(other);
        ctx.docManager.forceCloseDocument(ctx, *std::exchange(piece.doc, other));
        process_events();
        CHECK(piece.play("dev", 8) == played[0][0]);
        CHECK(piece.play("dev", 8, 1100.) == played[0][3]);
      }
    }
  });
}

TEST_CASE(
    "A device or an address comes, goes and changes its name while messages play",
    "[messages][addresses][devices]")
{
  const bool states = GENERATE(false, true);
  CAPTURE(states);
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece piece{ctx};
    piece.load("dev", {{"a", 0.f}});
    std::vector<std::pair<double, State::Message>> all;
    for(int i = 0; i < 40; i++)
    {
      all.push_back({i * 256. + 10., {address("dev:/a"), float(i)}});
      all.push_back({i * 256. + 20., {address("dev:/late"), float(i)}});
    }
    states ? piece.in_states(all) : piece.in_process(all);
    piece.reset("dev");

    Stepper step{*piece.doc, frames};
    const auto tick = [&](const QString& device = "dev") {
      step.tick();
      std::vector<std::string> res;
      if(!device.isEmpty())
        for(const auto& s : piece.received(device))
          res.push_back(s.toStdString());
      return res;
    };
    using arrived = std::vector<std::string>;
    CHECK(tick() == arrived{"/a f 0"});

    piece.add("dev", {"late", 0.f});
    piece.received("dev");
    CHECK(tick() == arrived{"/a f 1", "/late f 1"});

    const int before = piece.index();
    piece.submit<Explorer::Command::Remove>(piece.devices(), *piece.node("dev"));
    REQUIRE(!piece.node("dev"));
    tick({});
    tick({});

    piece.undo_to(before);
    REQUIRE(piece.parameter("dev", "a"));
    piece.reset("dev");
    CHECK(tick() == arrived{"/a f 4", "/late f 4"});

    // Another name: the messages are for a device there is no more
    auto renamed = piece.node("dev")->get<Device::DeviceSettings>();
    renamed.name = "other";
    piece.submit<Explorer::Command::UpdateDeviceSettings>(piece.devices(), "dev", renamed);
    REQUIRE(piece.parameter("other", "a"));
    piece.reset("other");
    CHECK(tick("other").empty());
    piece.undo_to(before);
    REQUIRE(piece.parameter("dev", "a"));
    piece.reset("dev");
    CHECK(tick() == arrived{"/a f 6", "/late f 6"});
  });
}

TEST_CASE(
    "Without value compilation, nothing is sent of what is before a jump",
    "[messages][addresses][transport]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Execution::Settings::Model>();
    const bool at_start = settings.getValueCompilation();
    const bool while_playing = settings.getTransportValueCompilation();
    CHECK(at_start);
    CHECK(!while_playing);

    Piece piece{ctx};
    piece.load("dev", all_parameters());
    const auto start = piece.index();
    const bool all = GENERATE(false, true);
    CAPTURE(all);
    settings.setValueCompilation(all);
    settings.setTransportValueCompilation(all);

    piece.in_states(
        {{300., {address("dev:/float"), 0.5f}}, {300., {address("dev:/int"), 1}}});
    const auto check = [&](QStringList with_states) {
      with_states.sort();
      const auto sorted = [](QStringList l) {
        l.sort();
        return l;
      };

      QStringList got;
      for(const auto& s : piece.play("dev", 1, 1000.))
        got << s.message;
      CHECK(sorted(got) == with_states);

      piece.reset("dev");
      auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
      exec.request_play_global(true);
      REQUIRE(score::test::wait_until(
          [&] { return exec.execution_time() > piece.samples(2000.); }, 5000));
      piece.received("dev");
      exec.on_transport(piece.samples(1000.));
      score::test::wait_until([] { return false; }, 200);
      CHECK(sorted(piece.received("dev")) == with_states);
      exec.request_stop();
      process_events();
    };

    check(all ? QStringList{"/float f 0.5", "/int i 1"} : QStringList{});
    piece.in_process({{100., {address("dev:/float"), 0.25f}}});
    check(all ? QStringList{"/float f 0.5", "/int i 1"} : QStringList{});

    piece.undo_to(start);
    settings.setValueCompilation(at_start);
    settings.setTransportValueCompilation(while_playing);
  });
}

TEST_CASE(
    "An address goes away under what plays, and comes back",
    "[messages][addresses][devices]")
{
  enum Where
  {
    process,
#if defined(SCORE_TEST_HAS_CLIPS)
    states,
    clips
  };
  const int from = GENERATE(process, states, clips);
#else
    states
  };
  const int from = GENERATE(process, states);
#endif
  CAPTURE(from);
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece piece{ctx};
    piece.load("dev", {{"a", 0.f}, {"b", 0.f}});
    std::vector<std::pair<double, State::Message>> all;
    for(int i = 0; i < 40; i++)
      for(const auto* a : {"dev:/a", "dev:/b"})
        all.push_back({i * double(frames) + 10., {address(a), float(i)}});
#if defined(SCORE_TEST_HAS_CLIPS)
    from == process  ? piece.in_process(all)
    : from == states ? piece.in_states(all)
                     : piece.in_clips(all);
#else
    from == process ? piece.in_process(all) : piece.in_states(all);
#endif

    // What listens to it: the trigger of a scene, and one that playback waits for
    const auto never = State::parseExpression(QStringLiteral("{ %dev:/a% > 1000 }"));
    REQUIRE(never);
    auto& root = base_interval(*piece.doc);
    piece.submit<Scenario::Command::AddScene>(root, QStringLiteral("Verse"));
    piece.submit<Scenario::Command::SetSceneTrigger>(
        root, root.scenes()->scenes[0].id, *never);
    {
      auto& scenar = base_scenario(*piece.doc);
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, piece.ctx()};
      auto& start = m.createState(scenar, scenar.startEvent().id(), 0.95);
      auto& itv = m.createIntervalAfter(scenar, start.id(), {piece.samples(5), 0.95});
      m.commit();
      piece.submit<Scenario::Command::SetTrigger>(Scenario::endTimeSync(itv, scenar), *never);
    }
    piece.reset("dev");

    Stepper step{*piece.doc, frames};
    const auto tick = [&] {
      step.tick();
      std::vector<std::string> res;
      for(const auto& s : piece.received("dev"))
        res.push_back(s.toStdString());
      ossia::sort(res);
      return res;
    };
    const auto offset = [&](double sample) {
      const auto to = step.plug.context().time(piece.samples(sample));
      step.plug.context().executionQueue.enqueue(
          [&itv = *step.plug.baseScenario()->baseInterval().OSSIAInterval(), to] {
        itv.offset(to);
      });
    };
    const auto at = [](const std::string& s) { return s.starts_with("/a"); };
    using arrived = std::vector<std::string>;
    CHECK(tick() == arrived{"/a f 0", "/b f 0"});

    const int before = piece.index();
    const auto* a = Device::try_getNodeFromString(
        piece.devices().rootNode(), {QStringLiteral("dev"), QStringLiteral("a")});
    REQUIRE(a);
    piece.submit<Explorer::Command::Remove>(piece.devices(), Device::NodePath{*a});
    REQUIRE(!piece.parameter("dev", "a"));
    CHECK(tick() == arrived{"/b f 1"});

    // The values that hold there are looked for
    offset(5. * frames + 100.);
    auto got = tick();
    CHECK(ossia::contains(got, "/b f 5"));
    CHECK(ossia::none_of(got, at));

    // Between the seek and the tick that sends what it kept
    piece.undo_to(before);
    REQUIRE(piece.parameter("dev", "a"));
    score::test::settle();
    CHECK(ossia::any_of(tick(), at));
    offset(9. * frames + 100.);
    step.commands();
    // States have sent theirs already, while the address was there
    auto sent = piece.received("dev");
    a = Device::try_getNodeFromString(
        piece.devices().rootNode(), {QStringLiteral("dev"), QStringLiteral("a")});
    REQUIRE(a);
    piece.submit<Explorer::Command::Remove>(piece.devices(), Device::NodePath{*a});
    got = tick();
    CHECK((sent.contains("/b f 9") || ossia::contains(got, "/b f 9")));
    CHECK(ossia::none_of(got, at));
    for(int i = 0; i < 4; i++)
      CHECK(ossia::none_of(tick(), at));
  });
}

TEST_CASE("The local addresses get the messages of a State", "[messages][addresses][local]")
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece piece{ctx};
    auto* smooth = add_process(
        *piece.doc, QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467"), {});
    REQUIRE(smooth);
    piece.submit<Process::SetProcessScriptable>(*smooth, true);
    const auto a = LocalTree::scriptableAddress(control_named(*smooth, "Amount"));
    REQUIRE(a.isSet());
    CHECK(a.device == "score");
    const auto& control = control_named(*smooth, "Amount");
    const auto start = piece.index();
    std::vector<Stepper::values> heard[2];
    for(int i : {0, 1})
    {
      const std::vector<std::pair<double, State::Message>> all{
          {0., {State::AddressAccessor{a}, 0.1f}},
          {100., {State::AddressAccessor{a}, 0.3f}},
          {255., {State::AddressAccessor{a}, 1}},
          {300., {State::AddressAccessor{a}, 0.5f}}};
      i ? piece.in_states(all) : piece.in_process(all);
      Stepper step{*piece.doc, frames};
      step.between = [&] { heard[i].push_back(step.received(control)); };
      step.tick();
      step.tick();
      step.tick();
      step.stop();
      piece.undo_to(start);
    }
    CHECK(heard[0] == heard[1]);
    CHECK(heard[0]
          == std::vector<Stepper::values>{
              {{0, 0.1f}, {100, 0.3f}, {255, 1.f}}, {{44, 0.5f}}, {}});
  });
}

namespace
{
//! The MIDI output of the application, on a port of this test
struct MidiSink final : Device::OwningDeviceInterface
{
  explicit MidiSink(const libremidi::output_port& port)
      : OwningDeviceInterface{Device::DeviceSettings{{}, "midi", {}}}
  {
    using namespace ossia::net::midi;
    libremidi::output_configuration conf;
    auto protocol = std::make_unique<midi_protocol>(
        std::make_shared<ossia::net::network_context>(),
        midi_protocol_configuration{"midi"}, conf,
        libremidi::midi_out_configuration_for(libremidi::API::ALSA_SEQ));
    auto& p = *protocol;
    auto dev = std::make_shared<midi_device>("midi", std::move(protocol));
    REQUIRE(p.set_info(midi_info{port, false}));
    dev->create_full_tree();
    m_dev = std::move(dev);
  }
  bool reconnect() override { return true; }
};
}

TEST_CASE("A MIDI output gets the messages of a State", "[messages][addresses][midi]")
{
  using bytes = std::vector<uint8_t>;
  const auto apis = libremidi::available_apis();
  if(!ossia::contains(apis, libremidi::API::ALSA_SEQ))
    SKIP("No ALSA sequencer in this build");

  std::mutex mutex;
  std::condition_variable cv;
  std::vector<bytes> arrived;
  libremidi::input_configuration conf;
  conf.on_message = [&](libremidi::message&& m) {
    std::lock_guard lock{mutex};
    arrived.emplace_back(m.bytes.begin(), m.bytes.end());
    cv.notify_all();
  };
  libremidi::midi_in in{
      conf, libremidi::midi_in_configuration_for(libremidi::API::ALSA_SEQ)};
  const std::string sink = "score messages sink";
  if(in.open_virtual_port(sink) != stdx::error{})
    SKIP("Cannot open an ALSA sequencer port");
  std::optional<libremidi::output_port> port;
  for(int attempt = 0; attempt < 20 && !port; attempt++)
  {
    libremidi::observer_configuration obs_conf;
    obs_conf.track_virtual = true;
    libremidi::observer obs{
        obs_conf, libremidi::observer_configuration_for(libremidi::API::ALSA_SEQ)};
    for(const auto& p : obs.get_output_ports())
      if(p.port_name == sink)
        port = p;
    if(!port)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if(!port)
    SKIP("The ALSA sequencer does not list the virtual port");

  run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece piece{ctx};
    piece.devices().list().addDevice(new MidiSink{*port});
    REQUIRE(piece.devices().list().findDevice("midi")->connected());

    const std::vector<std::pair<double, State::Message>> all{
        {10., {address("midi:/1/on/60"), 100}},
        {20., {address("midi:/1/on"), List{64, 90}}},
        {30., {address("midi:/2/control/74"), 33}},
        {40., {address("midi:/3/program"), 5}},
        {300., {address("midi:/1/off/60"), 0}},
        {310., {address("midi:/1/off"), List{64, 0}}},
        {320., {address("midi:/16/control"), List{7, 127}}}};
    const std::vector<bytes> expected{{0x90, 60, 100}, {0x90, 64, 90}, {0xB1, 74, 33},
                                      {0xC2, 5},       {0x80, 60, 0},  {0x80, 64, 0},
                                      {0xBF, 7, 127}};
    const auto start = piece.index();
    for(const bool states : {false, true})
    {
      CAPTURE(states);
      arrived.clear();
      states ? piece.in_states(all) : piece.in_process(all);
      Stepper step{*piece.doc, frames};
      const auto after = [&](std::size_t n) {
        step.tick();
        std::unique_lock lock{mutex};
        cv.wait_for(lock, std::chrono::seconds(2), [&] { return arrived.size() >= n; });
        return arrived;
      };
      CHECK(after(4) == std::vector<bytes>(expected.begin(), expected.begin() + 4));
      CHECK(after(7) == expected);
      step.stop();
      piece.undo_to(start);
    }
  });
}
