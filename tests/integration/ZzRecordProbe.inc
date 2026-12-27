#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>
TEST_CASE("probe2", "[probe2][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using O = Recording::RecordOptions;
    const auto at = [](double ms) { return TimeVal::fromMsecs(ms); };
    const auto show = [&](const Scenario::IntervalModel& itv) {
      for(auto& p : itv.processes) {
        double sec = 0, lo = 0, hi = 0;
        if(auto* snd = qobject_cast<Media::Sound::ProcessModel*>(&p)) { int ch{}; auto v = score::test::read_wav(snd->file()->absoluteFileName(), ch); sec = double(v.size())/ch/44100.; for(auto x : v) hi = std::max(hi, double(x)); for(auto x: v) if(x>0){lo=x;break;} }
        std::printf("    %s offset %.1f loops %d/%.0f muted %d file %.3fs from %.0f to %.0f\n", p.metadata().getName().toStdString().c_str(), p.startOffset().msec(), p.loops(), p.loopDuration().msec(), p.muted(), sec, lo*1e6/44.1, hi*1e6/44.1);
      }
    };
    const auto finish = [&](Fixture& f, Recording::RecordSession* s, int ms) {
      if(!s) { std::printf("  NOT STARTED\n"); return; }
      std::vector<Recording::RecordSession::Take> takes;
      QObject::connect(s, &Recording::RecordSession::finished, s, [&, s] { takes = s->takes(); });
      spin(ms);
      std::printf("  preview at %.0f\n", Process::LiveTakes::instance().takes().empty() ? -1. : TimeVal{Process::LiveTakes::instance().takes()[0]->start}.msec());
      f.rec.stopSession();
      spin_until([&] { return !f.rec.session(); }, 5000);
      f.exec.request_stop(); spin(100);
      for(auto& t : takes) std::printf("  take %.0f..%.0f\n", TimeVal{t.startDate}.msec(), TimeVal{t.endDate}.msec());
    };
    const auto feed = [&](Fixture& f, QTimer& sends) {
      auto dev = f.ctx.plugin<Explorer::DeviceDocumentPlugin>().list().findDevice(device);
      auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/x");
      static float value; value = 0;
      QObject::connect(&sends, &QTimer::timeout, [node] { node->get_parameter()->push_value(value += 0.01f); });
      sends.start(20);
    };
    for(int where = 0; where < 2; where++)
      for(int source = 0; source < 3; source++)
        for(int mode = 0; mode < 3; mode++)
        {
          Fixture f{ctx};
          Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
          auto& st = m.createState(f.scenario, f.scenario.startEvent().id(), 0.4);
          auto& wait = m.createIntervalAfter(f.scenario, st.id(), {at(3000), 0.4});
          auto& box = m.createIntervalAfter(f.scenario, wait.endState(), {at(8000), 0.4});
          const auto& in = where ? box : f.root;
          auto* track = qobject_cast<Clips::Track::Model*>(m.createProcessInNewSlot(in, UuidKey<Process::ProcessModel>::fromString(QStringLiteral(TRACK_UUID)), {}));
          Process::ProcessModel* sound = f.sound;
          if(source == 1) sound = m.createProcessInNewSlot(in, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), f.dir.filePath("ramp.wav"));
          m.commit();
          QTimer sends; feed(f, sends);
          f.exec.request_play_from_here(at(where ? 3500 : 500));
          spin_until([&] { return where ? box.executing() : f.ctx.plugin<Execution::DocumentPlugin>().isPlaying(); });
          spin(400);
          O o; o.passes = O::Passes(mode); o.passBars = 0.25; o.takesHost = track; o.takesDate = at(200);
          std::printf("\n== track %s, %s, mode %d\n", where ? "in a box at 3 s" : "in the root", source == 0 ? "sound of the root" : source == 1 ? "sound beside it" : "address", mode);
          auto* s = source < 2 ? f.rec.startSession(f.ctx, {sound->outlets()[0]}, o) : f.rec.recordAddressesInto(const_cast<Scenario::IntervalModel&>(in), {State::Address{device, {"x"}}}, Recording::AddressPlacement::Automations, {}, o);
          finish(f, s, 1200);
          for(auto& c : track->clips) { std::printf("  clip %.0f..%.0f content %.0f start %.0f\n", c.start().msec(), c.end().msec(), c.content().duration.defaultDuration().msec(), c.placement().settings.contentStart.msec()); show(c.content()); }
        }
    for(int source = 0; source < 3; source++)
      for(int mode = 0; mode < 3; mode++)
        for(double length : {4000., 600.})
        {
          Fixture f{ctx};
          Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
          auto* l = qobject_cast<Clips::Launcher::Model*>(m.createProcessInNewSlot(f.root, Metadata<ConcreteKey_k, Clips::Launcher::Model>::get(), {}));
          m.commit();
          Id<Clips::LauncherClip> id;
          {
            Scenario::Command::Macro m{new Clips::Command::EditLauncher, f.ctx};
            Clips::Launcher::Grid g{m, *l};
            const auto [lane, scene] = g.cell({0, 0});
            id = g.edit.create(*l, lane, scene, at(length), [&](Clips::LauncherClip& c) {
              auto p = c.placement(); p.launch.quantization = 0.; c.setPlacement(p); });
            m.submit(new Clips::Command::AddClips{g.edit.finish()});
            m.commit();
          }
          auto& clip = l->clips.at(id);
          auto& content = clip.content();
          Process::ProcessModel* sound = f.sound;
          { Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, f.ctx};
            auto* p = m.createProcessInNewSlot(content, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), f.dir.filePath("ramp.wav"));
            if(source == 1) sound = p;
            m.commit(); }
          QTimer sends; feed(f, sends);
          f.exec.request_play_global(true);
          spin_until([&] { return f.ctx.plugin<Execution::DocumentPlugin>().isPlaying(); });
          spin(1000);
          Clips::Launcher::launch(*l, Clips::Launcher::Request{.clip = id});
          spin_until([&] { return content.executing(); });
          spin(300);
          O o; o.passes = O::Passes(mode); o.passBars = 0.25; 
          std::printf("\n== launcher clip of %.0f, %s, mode %d\n", length, source == 0 ? "sound of the root" : source == 1 ? "sound in it" : "address", mode);
          if(source == 0) o.takesInto = &content;
          auto* s = source < 2 ? f.rec.startSession(f.ctx, {sound->outlets()[0]}, o) : f.rec.recordAddressesInto(content, {State::Address{device, {"x"}}}, Recording::AddressPlacement::Automations, {}, o);
          finish(f, s, 1200);
          std::printf("  content %.0f\n", content.duration.defaultDuration().msec()); show(content);
        }
    std::fflush(stdout);
  });
}
