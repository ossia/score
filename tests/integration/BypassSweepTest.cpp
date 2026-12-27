// Every process that can be made without a file or a device plays, and is
// bypassed and muted while it does: what enters it comes out of it unchanged,
// or nothing does.

#include "BypassRig.hpp"

#include <Process/ProcessList.hpp>

#include <core/presenter/DocumentManager.hpp>


using namespace score::test;
using namespace score::test::bypass;

namespace
{
constexpr int parts = 4;

QByteArray uuid(const Process::ProcessModelFactory& f)
{
  return score::uuids::toByteArray(f.concreteKey().impl());
}

std::vector<const Process::ProcessModelFactory*>
factories(const score::GUIApplicationContext& ctx)
{
  std::vector<const Process::ProcessModelFactory*> all;
  for(const Process::ProcessModelFactory& f :
      ctx.interfaces<Process::ProcessFactoryList>())
    if(!(f.flags() & Process::ProcessFlags::RequiresCustomData))
      all.push_back(&f);
  std::ranges::sort(all, {}, [](auto* f) { return uuid(*f); });
  return all;
}

void sweep(int part)
{
  run_in_app([&](const score::GUIApplicationContext& ctx) {
    int played = 0, passing = 0;
    const auto all = factories(ctx);
    for(std::size_t i = part; i < all.size(); i += parts)
    {
      const auto& f = *all[i];
      CAPTURE(f.prettyName().toStdString(), uuid(f).toStdString());
      std::fprintf(stderr, "bypass sweep: %s %s\n", uuid(f).constData(), qPrintable(f.prettyName()));
      auto& doc = *new_document(ctx);
      if(auto p = add_process(doc, QString::fromLatin1(uuid(f)), f.customConstructionData()))
      {
        const auto passes = [&]() -> Layout {
          const auto ports = p->bypassPorts();
          if(!ports)
            return {{}, -1};
          CHECK(ports->outlet == p->outlets().front());
          return {{}, int(ossia::find(p->inlets(), ports->inlet) - p->inlets().begin())};
        };
        Rig r{doc, *p, passes()};
        if(r.start())
        {
          played++;
          passing += r.all[0].passes >= 0;
          r.buffers(4);
          for(auto s : {Bypassed, Muted, On, Bypassed, On, Muted, Bypassed})
          {
            r.all = {passes()};
            r.switch_to(s);
          }
        }
      }
      ctx.docManager.forceCloseDocument(ctx, doc);
      QApplication::processEvents();
      flush_deferred_deletes();
    }
    WARN(played << " processes played, " << passing << " let their input through");
    CHECK(played > 50);
    CHECK(passing > 10);
  });
}
}

TEST_CASE("Every process is bypassed while it plays", "[bypass][sweep]")
{
  sweep(SCORE_TEST_PART);
}
