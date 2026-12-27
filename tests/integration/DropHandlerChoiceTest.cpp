// What a dropped file becomes when several drop handlers take its extension:
// the ones that do not accept its content are not asked, the ones another
// supersedes neither, and the user chooses among the rest, once per extension,
// in a menu at the drop. Without a chooser (recordings, scripts) every one
// that remains makes its processes, as before there was a choice.
//
// Through ProcessDropHandlerList with handlers of the test's own, through the
// real registry with every plug-in of the build, and through the scenario view
// with real drop, mouse and key events.

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Gfx/Video/Process.hpp>
#include <Dataflow/HostLayer.hpp>
#include <Effect/EffectLayer.hpp>
#include <Media/Sound/Drop/SoundDrop.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Nodal/Process.hpp>
#include <Patternist/PatternModel.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Document/State/StateView.hpp>

#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/flat_set.hpp>

#include <QApplication>
#include <QFile>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QScreen>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/DroppedFiles.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

#include <cstdio>
#include <typeinfo>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}

using namespace score::test;
namespace
{
using Handler = Process::ProcessDropHandler;
using Key = Handler::ConcreteKey;

QString make_file(const QString& path, const QByteArray& data)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(data) == data.size());
  return path;
}

QMimeData& with_files(QMimeData& mime, const QStringList& files)
{
  QList<QUrl> urls;
  for(const auto& f : files)
    urls.push_back(QUrl::fromLocalFile(f));
  mime.setUrls(urls);
  return mime;
}

//! A handler of the test: takes `extensions`, accepts what `accept` says,
//! supersedes `superseded`, and makes one drop per file named after itself.
//! With `custom`, it reads the drop as a whole and records the URLs it got.
class Fake : public Handler
{
public:
  QString tag;
  QSet<QString> extensions;
  std::function<bool(const score::FilePath&)> accept;
  std::vector<Key> superseded;
  UuidKey<Process::ProcessModel> made
      = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();
  bool custom{};
  mutable std::vector<QList<QUrl>> customSeen;

  QSet<QString> fileExtensions() const noexcept override { return extensions; }
  bool accepts(const score::FilePath& p) const noexcept override
  {
    return accept ? accept(p) : true;
  }
  std::vector<Key> supersedes() const noexcept override { return superseded; }
  UuidKey<Process::ProcessModel> processKey() const noexcept override { return made; }

private:
  void make(std::vector<ProcessDrop>& drops, const QString& name) const
  {
    ProcessDrop d;
    d.creation.key = made;
    d.creation.prettyName = tag + ":" + name;
    drops.push_back(std::move(d));
  }

  void dropCustom(
      std::vector<ProcessDrop>& drops, const QMimeData& mime,
      const score::DocumentContext&) const override
  {
    if(!custom)
      return;
    customSeen.push_back(mime.urls());
    for(const auto& u : mime.urls())
      make(drops, QFileInfo{u.toLocalFile()}.fileName());
  }

  void dropPath(
      std::vector<ProcessDrop>& drops, const score::FilePath& path,
      const score::DocumentContext&) const noexcept override
  {
    make(drops, path.filename);
  }
};

#define FAKE(Name, Uuid)        \
  class Name final : public Fake \
  {                              \
    SCORE_CONCRETE(Uuid)         \
  };
FAKE(FakeA, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a001")
FAKE(FakeB, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a002")
FAKE(FakeC, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a003")
FAKE(FakeD, "3f0c7a52-1d4e-4c0a-9a35-6c2b51f0a004")
#undef FAKE

template <typename T>
T& add(Process::ProcessDropHandlerList& list, QString tag, QSet<QString> ext)
{
  auto h = std::make_unique<T>();
  auto& ref = *h;
  ref.tag = std::move(tag);
  ref.extensions = std::move(ext);
  list.insert(std::move(h));
  return ref;
}

QStringList names(const std::vector<Handler::ProcessDrop>& drops)
{
  QStringList res;
  for(auto& d : drops)
    res.push_back(d.creation.prettyName);
  res.sort();
  return res;
}

QSet<QString> as_qset(const QStringList& l)
{
  return {l.begin(), l.end()};
}

using HandlerSet = ossia::flat_set<const Handler*>;
HandlerSet as_set(const std::vector<const Handler*>& v)
{
  return {v.begin(), v.end()};
}

//! The names of the drops, in the order they come
QStringList ordered_names(const std::vector<Handler::ProcessDrop>& drops)
{
  QStringList res;
  for(auto& d : drops)
    res.push_back(d.creation.prettyName);
  return res;
}

score::FilePath file_path(const QString& f)
{
  const QFileInfo i{f};
  return {.absolute = f, .relative = f, .filename = i.fileName(), .basename = i.baseName()};
}

//! A short AVI: a 16x16 raw video stream, 10 frames at 10 fps, and a mono
//! 8 kHz PCM sound stream of the same second. Raw codecs: no encoder needed.
void write_avi(const QString& path)
{
  const QByteArray p = path.toUtf8();
  AVFormatContext* oc{};
  REQUIRE(avformat_alloc_output_context2(&oc, nullptr, "avi", p.constData()) >= 0);
  REQUIRE(oc);

  AVStream* vs = avformat_new_stream(oc, nullptr);
  vs->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
  vs->codecpar->codec_id = AV_CODEC_ID_RAWVIDEO;
  vs->codecpar->format = AV_PIX_FMT_BGR24;
  vs->codecpar->width = 16;
  vs->codecpar->height = 16;
  // The AVI muxer computes the row stride of raw RGB from this, not from format.
  vs->codecpar->bits_per_coded_sample = 24;
  vs->time_base = AVRational{1, 10};
  vs->avg_frame_rate = AVRational{10, 1};

  AVStream* as = avformat_new_stream(oc, nullptr);
  as->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
  as->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
  as->codecpar->format = AV_SAMPLE_FMT_S16;
  as->codecpar->sample_rate = 8000;
  av_channel_layout_default(&as->codecpar->ch_layout, 1);
  as->codecpar->bits_per_coded_sample = 16;
  as->codecpar->block_align = 2;
  as->codecpar->bit_rate = 8000 * 16;
  as->time_base = AVRational{1, 8000};

  REQUIRE(avio_open(&oc->pb, p.constData(), AVIO_FLAG_WRITE) >= 0);
  REQUIRE(avformat_write_header(oc, nullptr) >= 0);

  AVPacket* pkt = av_packet_alloc();
  for(int f = 0; f < 10; f++)
  {
    REQUIRE(av_new_packet(pkt, 16 * 16 * 3) == 0);
    std::fill_n(pkt->data, pkt->size, uint8_t(f * 20));
    pkt->stream_index = vs->index;
    pkt->pts = pkt->dts = av_rescale_q(f, AVRational{1, 10}, vs->time_base);
    pkt->duration = av_rescale_q(1, AVRational{1, 10}, vs->time_base);
    pkt->flags |= AV_PKT_FLAG_KEY;
    REQUIRE(av_interleaved_write_frame(oc, pkt) == 0);

    REQUIRE(av_new_packet(pkt, 800 * 2) == 0);
    auto* s = reinterpret_cast<int16_t*>(pkt->data);
    for(int i = 0; i < 800; i++)
      s[i] = int16_t((i % 40) * 500 - 10000);
    pkt->stream_index = as->index;
    pkt->pts = pkt->dts = av_rescale_q(f * 800, AVRational{1, 8000}, as->time_base);
    pkt->duration = av_rescale_q(800, AVRational{1, 8000}, as->time_base);
    pkt->flags |= AV_PKT_FLAG_KEY;
    REQUIRE(av_interleaved_write_frame(oc, pkt) == 0);
  }
  av_packet_free(&pkt);
  REQUIRE(av_write_trailer(oc) == 0);
  avio_closep(&oc->pb);
  avformat_free_context(oc);
}

//! A second of mono 16-bit PCM at 8 kHz
void write_wav(const QString& path)
{
  QByteArray d;
  auto u32 = [&](uint32_t v) { d.append(reinterpret_cast<const char*>(&v), 4); };
  auto u16 = [&](uint16_t v) { d.append(reinterpret_cast<const char*>(&v), 2); };
  const uint32_t n = 8000;
  d += "RIFF";
  u32(36 + n * 2);
  d += "WAVEfmt ";
  u32(16);
  u16(1);
  u16(1);
  u32(8000);
  u32(16000);
  u16(2);
  u16(16);
  d += "data";
  u32(n * 2);
  for(uint32_t i = 0; i < n; i++)
    u16(uint16_t(int16_t((i % 40) * 500 - 10000)));
  make_file(path, d);
}

Scenario::ScenarioPresenter& rootScenarioPresenter(
    const score::GUIApplicationContext& ctx, score::Document& doc,
    const Scenario::ProcessModel& scenario)
{
  QApplication::processEvents();
  static_cast<Scenario::ScenarioDocumentPresenter&>(*doc.presenter()->presenterDelegate())
      .focusFrontProcess();
  auto* pres = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                   .focusedPresenter();
  REQUIRE(pres);
  REQUIRE(&pres->model() == &scenario);
  return *pres;
}

void sendDrop(Scenario::ScenarioPresenter& pres, QPointF pos, QMimeData& mime)
{
  auto& view = pres.view();
  QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
  ev.setPos(pos);
  ev.setMimeData(&mime);
  ev.setPossibleActions(Qt::CopyAction);
  ev.setProposedAction(Qt::CopyAction);
  view.scene()->sendEvent(&view, &ev);
  score::test::settle();
}

std::vector<Process::ProcessModel*>
newProcesses(const Scenario::ProcessModel& sc, int intervalsBefore)
{
  std::vector<Process::ProcessModel*> res;
  if(int(sc.intervals.size()) <= intervalsBefore)
    return res;
  for(auto& itv : sc.intervals)
    for(auto& p : itv.processes)
      res.push_back(&p);
  return res;
}
}

TEST_CASE("Drop handlers: who is asked for a file", "[drop][choice]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString a = make_file(dir.filePath("a.zzq"), "a");
    const QString b = make_file(dir.filePath("b.zzq"), "b");
    const QString c = make_file(dir.filePath("c.zzq"), "c");
    const QString r = make_file(dir.filePath("r.zzr"), "r");
    const QString u = make_file(dir.filePath("u.ZZQ"), "u");

    Process::ProcessDropHandlerList list;

    SECTION("A handler that does not accept the content is not asked")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      hb.accept = [](const score::FilePath&) { return false; };
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&ha});

      int asked = 0;
      QMimeData mime;
      const auto drops = list.getDrop(
          with_files(mime, {a}), doc->context(), [&](const Process::DropQuestion&) {
            asked++;
            return nullptr;
          });
      CHECK(asked == 0);
      CHECK(names(drops) == QStringList{"A:a.zzq"});
    }

    SECTION("Extensions are matched without case")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      CHECK(list.candidates(file_path(u)) == std::vector<const Handler*>{&ha});
    }

    SECTION("A superseded handler is not offered")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      hb.superseded = {FakeA::static_concreteKey()};
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&hb});

      // Only where the superseding handler accepts the file
      hb.accept = [](const score::FilePath&) { return false; };
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&ha});
    }

    SECTION("Supersession follows a chain of handlers that accept the file")
    {
      add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      auto& hc = add<FakeC>(list, "C", {"zzq"});
      hc.superseded = {FakeB::static_concreteKey()};
      hb.superseded = {FakeA::static_concreteKey()};
      CHECK(list.candidates(file_path(a)) == std::vector<const Handler*>{&hc});

      // B refusing the file, A is not superseded: the user chooses A or C
      hb.accept = [](const score::FilePath&) { return false; };
      CHECK(as_set(list.candidates(file_path(a))).size() == 2);
      CHECK(as_set(list.candidates(file_path(a))).count(&hc) == 1);
    }

    SECTION("Handlers that supersede each other are all offered")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      auto& hb = add<FakeB>(list, "B", {"zzq"});
      ha.superseded = {FakeB::static_concreteKey()};
      hb.superseded = {FakeA::static_concreteKey()};
      CHECK(as_set(list.candidates(file_path(a))) == HandlerSet{&ha, &hb});
    }

    SECTION("One question per extension, whatever the number of files")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq", "zzr"});
      auto& hb = add<FakeB>(list, "B", {"zzq", "zzr"});

      std::vector<Process::DropQuestion> asked;
      QMimeData mime;
      const auto drops = list.getDrop(
          with_files(mime, {a, r, b, c}), doc->context(),
          [&](const Process::DropQuestion& q) -> const Handler* {
            asked.push_back(q);
            return q.extension == "zzq" ? static_cast<const Handler*>(&hb) : &ha;
          });
      REQUIRE(asked.size() == 2);
      CHECK(asked[0].extension == "zzq");
      CHECK(asked[0].files == 3);
      CHECK(as_set(asked[0].candidates) == HandlerSet{&ha, &hb});
      CHECK(asked[1].extension == "zzr");
      CHECK(asked[1].files == 1);
      CHECK(names(drops) == QStringList{"A:r.zzr", "B:a.zzq", "B:b.zzq", "B:c.zzq"});
    }

    SECTION("Cancelling cancels the whole drop")
    {
      add<FakeA>(list, "A", {"zzq", "zzr"});
      add<FakeB>(list, "B", {"zzq"});
      add<FakeC>(list, "C", {"zzr"});

      int asked = 0;
      QMimeData mime;
      const auto drops = list.getDrop(
          with_files(mime, {r, a}), doc->context(),
          [&](const Process::DropQuestion&) -> const Handler* {
            asked++;
            return nullptr;
          });
      CHECK(asked == 1);
      CHECK(drops.empty());
    }

    SECTION("Without a chooser, every handler that remains makes its processes")
    {
      add<FakeA>(list, "A", {"zzq"});
      add<FakeB>(list, "B", {"zzq"});
      auto& hc = add<FakeC>(list, "C", {"zzq"});
      hc.superseded = {FakeA::static_concreteKey()};
      QMimeData mime;
      const auto drops = list.getDrop(with_files(mime, {a, b}), doc->context());
      CHECK(names(drops) == QStringList{"B:a.zzq", "B:b.zzq", "C:a.zzq", "C:b.zzq"});
    }

    SECTION("The processes come in the order of the files")
    {
      // Two handlers that each make every file where it is
      add<FakeA>(list, "A", {"zzq"});
      add<FakeB>(list, "B", {"zzr"});
      QMimeData mime;
      const auto drops = list.getDrop(with_files(mime, {a, r, b}), doc->context());
      INFO(ordered_names(drops).join(", ").toStdString());
      CHECK(ordered_names(drops) == QStringList{"A:a.zzq", "B:r.zzr", "A:b.zzq"});
    }

    SECTION("One that reads the drop as a whole comes where its first file is")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq"});
      ha.custom = true;
      add<FakeB>(list, "B", {"zzr"});
      QMimeData mime;
      const auto drops = list.getDrop(with_files(mime, {r, a, b}), doc->context());
      INFO(ordered_names(drops).join(", ").toStdString());
      CHECK(ordered_names(drops) == QStringList{"B:r.zzr", "A:a.zzq", "A:b.zzq"});
    }

    SECTION("A cancelled chooser says so; files nobody takes do not")
    {
      add<FakeA>(list, "A", {"zzq"});
      add<FakeB>(list, "B", {"zzq"});
      QMimeData mime;
      bool cancelled = false;
      auto drops = list.getDrop(
          with_files(mime, {a}), doc->context(),
          [](const Process::DropQuestion&) -> const Handler* { return nullptr; },
          &cancelled);
      CHECK(drops.empty());
      CHECK(cancelled);

      const QString none = make_file(dir.filePath("n.zzn"), "n");
      QMimeData other;
      drops = list.getDrop(
          with_files(other, {none}), doc->context(),
          [](const Process::DropQuestion&) -> const Handler* { return nullptr; },
          &cancelled);
      CHECK(drops.empty());
      CHECK_FALSE(cancelled);
    }

    SECTION("A handler that reads the drop as a whole sees only its own files")
    {
      auto& ha = add<FakeA>(list, "A", {"zzq", "zzr"});
      ha.custom = true;
      auto& hb = add<FakeB>(list, "B", {"zzr"});
      hb.superseded = {FakeA::static_concreteKey()};

      QMimeData mime;
      with_files(mime, {a, r, b});
      mime.setData("application/x-score-test", "kept");
      const auto drops = list.getDrop(mime, doc->context());
      REQUIRE(ha.customSeen.size() == 1);
      CHECK(
          ha.customSeen[0]
          == QList<QUrl>{QUrl::fromLocalFile(a), QUrl::fromLocalFile(b)});
      CHECK(names(drops) == QStringList{"A:a.zzq", "A:b.zzq", "B:r.zzr"});
    }
  });
}

TEST_CASE(
    "Drop handlers: the registry's shared extensions are decided",
    "[drop][choice][audit]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto& handlers = ctx.interfaces<Process::ProcessDropHandlerList>();
    const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();

    // Sorted by key: the table of the report comes in order
    ossia::flat_map<QString, std::vector<const Handler*>> byExt;
    ossia::flat_map<QString, std::vector<const Handler*>> byMime;
    for(const auto& h : handlers)
    {
      for(const auto& m : h.mimeTypes())
        byMime[m.toLower()].push_back(&h);
      for(const auto& e : h.fileExtensions())
      {
        auto& v = byExt[e.toLower()];
        if(!ossia::contains(v, &h))
          v.push_back(&h);
      }
      for(const auto& k : h.supersedes())
      {
        INFO(typeid(h).name());
        CHECK(handlers.get(k) != nullptr);
        CHECK(k != h.concreteKey());
        if(auto* other = handlers.get(k))
          CHECK_FALSE(ossia::contains(other->supersedes(), h.concreteKey()));
      }
    }

    // A MIME type goes to one handler: a second one would never be asked
    for(const auto& [mime, hs] : byMime)
    {
      INFO(mime.toStdString());
      CHECK(hs.size() == 1);
    }

    // The table of the report: every extension of more than one handler
    for(const auto& [ext, hs] : byExt)
    {
      if(hs.size() < 2)
        continue;
      std::fprintf(stderr, "shared .%s:", ext.toUtf8().constData());
      for(auto* h : hs)
      {
        auto* f = factories.get(h->processKey());
        std::fprintf(
            stderr, " [%s -> %s, supersedes %d]", typeid(*h).name(),
            f ? f->prettyName().toUtf8().constData() : "?", int(h->supersedes().size()));
        // What the user would choose from is named
        INFO("." << ext.toStdString() << " " << typeid(*h).name());
        CHECK(f != nullptr);
      }
      std::fprintf(stderr, "\n");
    }
  });
}

#if __has_include(<Gfx/Video/Process.hpp>)
TEST_CASE(
    "Drop handlers: a video file is its video and the sound it brings, never a sound file "
    "process too",
    "[drop][choice][video]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString avi = dir.filePath("clip.avi");
    write_avi(avi);
    const QString wav = dir.filePath("tone.wav");
    write_wav(wav);

    const auto& handlers = ctx.interfaces<Process::ProcessDropHandlerList>();
    REQUIRE(handlers.get(Media::Sound::DropHandler::static_concreteKey()));
    REQUIRE(handlers.get(Gfx::Video::DropHandler::static_concreteKey()));

    // The sound handler takes the extension, the video handler supersedes it
    REQUIRE(Media::Sound::DropHandler{}.fileExtensions().contains("avi"));
    const auto cands = handlers.candidates(file_path(avi));
    REQUIRE(cands.size() == 1);
    CHECK(cands.front()->concreteKey() == Gfx::Video::DropHandler::static_concreteKey());

    const auto videoKey = Metadata<ConcreteKey_k, Gfx::Video::Model>::get();
    const auto soundKey = Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get();
    auto count = [](const std::vector<Handler::ProcessDrop>& drops, auto key) {
      return std::ranges::count_if(drops, [&](auto& d) { return d.creation.key == key; });
    };

    int asked = 0;
    const Process::DropChooser chooser = [&](const Process::DropQuestion&) -> const Handler* {
      asked++;
      return nullptr;
    };

    SECTION("alone")
    {
      QMimeData mime;
      const auto drops = handlers.getDrop(with_files(mime, {avi}), doc->context(), chooser);
      CHECK(asked == 0);
      CHECK(count(drops, videoKey) == 1);
      // The video handler's own sound, synchronized with it
      CHECK(count(drops, soundKey) == 1);
      CHECK(drops.size() == 2);
    }

    // The sound handler reads the drop as a whole: it made a sound file
    // process of the video file too.
    SECTION("with a sound file, either order")
    {
      for(const auto& files : {QStringList{wav, avi}, QStringList{avi, wav}})
      {
        QMimeData mime;
        const auto drops = handlers.getDrop(with_files(mime, files), doc->context(), chooser);
        CHECK(asked == 0);
        CHECK(count(drops, videoKey) == 1);
        CHECK(count(drops, soundKey) == 2);
        CHECK(drops.size() == 3);
      }
    }
  });
}
#endif

TEST_CASE(
    "Drop handlers: dropping a file several processes take asks which, in a menu",
    "[drop][choice][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::test::files_become_processes(ctx);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    auto& scenario = static_cast<Scenario::ProcessModel&>(*root.processes.begin());
    auto& pres = rootScenarioPresenter(ctx, *doc, scenario);
    auto& stack = doc->commandStack();

    // Two handlers of one extension: one makes scenarios, one patterns
    const auto scenarioKey = Metadata<ConcreteKey_k, Scenario::ProcessModel>::get();
    const auto patternKey = Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
    auto& handlers = const_cast<Process::ProcessDropHandlerList&>(
        ctx.interfaces<Process::ProcessDropHandlerList>());
    add<FakeC>(handlers, "C", {"zzq"}).made = scenarioKey;
    auto& fd = add<FakeD>(handlers, "D", {"zzq"});
    fd.made = patternKey;
    // Not the files that start with "x"
    fd.accept = [](const score::FilePath& p) { return !p.filename.startsWith('x'); };

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString one = make_file(dir.filePath("one.zzq"), "1");
    const QString two = make_file(dir.filePath("two.zzq"), "2");
    const QString other = make_file(dir.filePath("x.zzq"), "x");

    const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    const QString patternName = factories.get(patternKey)->prettyName();
    const QString scenarioName = factories.get(scenarioKey)->prettyName();
    const int intervals = int(scenario.intervals.size());
    const int index = stack.currentIndex();
    const QPointF pos{300., 60.};

    SECTION("Escape: nothing")
    {
      MenuDriver menus;
      menus.answer = [](QMenu& m) { press_escape(m); };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one}));
      CHECK(menus.shown == 1);
      CHECK(menus.title == "Import the .zzq file as");
      CHECK(as_qset(menus.items) == QSet<QString>{patternName, scenarioName});
      CHECK(std::ranges::all_of(menus.icons, [](bool b) { return b; }));
      CHECK(int(scenario.intervals.size()) == intervals);
      CHECK(stack.currentIndex() == index);
    }

    SECTION("An item clicked: its process, in one box, in one undo step")
    {
      MenuDriver menus;
      menus.answer = [&](QMenu& m) { click(m, patternName); };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one}));
      CHECK(menus.shown == 1);
      const auto made = newProcesses(scenario, intervals);
      REQUIRE(made.size() == 1);
      CHECK(made.front()->concreteKey() == patternKey);
      CHECK(stack.currentIndex() == index + 1);

      stack.undo();
      score::test::settle();
      CHECK(int(scenario.intervals.size()) == intervals);
    }

    SECTION("Files of the extension: asked once, all made as chosen")
    {
      MenuDriver menus;
      menus.answer = [&](QMenu& m) { click(m, scenarioName); };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one, two}));
      CHECK(menus.shown == 1);
      CHECK(menus.title == "Import 2 .zzq files as");
      const auto made = newProcesses(scenario, intervals);
      REQUIRE(made.size() == 2);
      for(auto* p : made)
        CHECK(p->concreteKey() == scenarioKey);
      CHECK(stack.currentIndex() == index + 1);
    }

    // The modifiers of the drop place the processes, not those still held
    // when an item of the menu is clicked
    SECTION("Shift at the drop, released in the menu: one box after the other")
    {
      // As a key of the window system: the application tracks its modifiers
      QWindow* main = QGuiApplication::focusWindow();
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
      REQUIRE(QGuiApplication::keyboardModifiers() == Qt::ShiftModifier);

      MenuDriver menus;
      menus.answer = [&](QMenu& m) {
        QWindowSystemInterface::handleKeyEvent(
            m.windowHandle(), QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        click(m, scenarioName);
      };
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {one, two}));
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();

      CHECK(menus.shown == 1);
      CHECK(int(scenario.intervals.size()) == intervals + 2);
      CHECK(newProcesses(scenario, intervals).size() == 2);
      CHECK(stack.currentIndex() == index + 1);
    }

    SECTION("Shift at a drop on a state, released in the menu: one box after the other")
    {
      // As a key of the window system: the application tracks its modifiers
      QWindow* main = QGuiApplication::focusWindow();
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
      REQUIRE(QGuiApplication::keyboardModifiers() == Qt::ShiftModifier);

      MenuDriver menus;
      menus.answer = [&](QMenu& m) {
        QWindowSystemInterface::handleKeyEvent(
            m.windowHandle(), QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
        click(m, scenarioName);
      };
      REQUIRE(!scenario.startEvent().states().empty());
      auto* state = pres.state(scenario.startEvent().states().front()).view();
      REQUIRE(state);
      QMimeData mime;
      with_files(mime, {one, two});
      QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      state->scene()->sendEvent(state, &ev);
      score::test::settle();
      QWindowSystemInterface::handleKeyEvent(
          main, QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();

      CHECK(menus.shown == 1);
      CHECK(int(scenario.intervals.size()) == intervals + 2);
      CHECK(stack.currentIndex() == index + 1);
    }

    SECTION("Escape in the nodal view of an interval: asked once, nothing")
    {
      // The full view's nodal canvas falls back to a process drop of its own
      // when the interval's drop handlers did not take the drop
      QGraphicsScene scene;
      Scenario::NodalIntervalView nodal{
          Scenario::NodalIntervalView::AllItems, root, pres.context().context,
          scene.addRect(QRectF{})};
      const auto processes = root.processes.size();

      MenuDriver menus;
      menus.answer = [](QMenu& m) { press_escape(m); };
      QMimeData mime;
      nodal.on_drop({10., 10.}, &with_files(mime, {one}));
      score::test::settle();
      CHECK(menus.shown == 1);
      CHECK(root.processes.size() == processes);
      CHECK(stack.currentIndex() == index);
    }

    SECTION("A file only one handler accepts: no question")
    {
      MenuDriver menus;
      QMimeData mime;
      sendDrop(pres, pos, with_files(mime, {other}));
      CHECK(menus.shown == 0);
      const auto made = newProcesses(scenario, intervals);
      REQUIRE(made.size() == 1);
      CHECK(made.front()->concreteKey() == scenarioKey);
    }
  });
}

TEST_CASE(
    "Drop handlers: a text file is offered as a pattern only when it reads as one",
    "[drop][choice][pattern]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString groove = make_file(
        dir.filePath("groove.txt"),
        "BD x---x---x---x---\nSD ----x-------x---\nCH x-x-x-x-x-x-x-x-\n");
    const QString data
        = make_file(dir.filePath("gait.txt"), "0\t1.5\t2\n0.01\t1.6\t2.1\n0.02\t1.7\t2.2\n");

    const auto& handlers = ctx.interfaces<Process::ProcessDropHandlerList>();
    const auto patternKey = Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
    auto offersPattern = [&](const QString& f) {
      return std::ranges::any_of(handlers.candidates(file_path(f)), [&](const Handler* h) {
        return h->processKey() == patternKey;
      });
    };
    CHECK(offersPattern(groove));
    CHECK_FALSE(offersPattern(data));

    // Other handlers of text files may be asked about too: the pattern is chosen
    QMimeData mime;
    const auto drops = handlers.getDrop(
        with_files(mime, {groove}), doc->context(),
        [&](const Process::DropQuestion& q) -> const Handler* {
          for(auto* h : q.candidates)
            if(h->processKey() == patternKey)
              return h;
          return nullptr;
        });
    CHECK(drops.size() == 1);
    CHECK(std::ranges::count_if(drops, [&](auto& d) {
      return d.creation.key == patternKey;
    }) == 1);
  });
}

TEST_CASE(
    "Drop handlers: a graph closed while the menu asks takes nothing",
    "[drop][choice][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& nodal = *qobject_cast<Nodal::Model*>(score::test::add_process(
        *doc,
        QString::fromUtf8(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
        {}));
    auto& root = score::test::base_interval(*doc);
    auto& pres = *score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(*doc);
    pres.setDisplayedProcess(&nodal);
    score::test::run_events_for(200);
    auto shown = ossia::get_if<Scenario::CentralProcessDisplay>(&pres.display());
    REQUIRE(shown);
    const QPointer host{dynamic_cast<Dataflow::HostPresenter*>(shown->presenter)};
    REQUIRE(host);

    auto& handlers = const_cast<Process::ProcessDropHandlerList&>(
        ctx.interfaces<Process::ProcessDropHandlerList>());
    const auto key = Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
    add<FakeC>(handlers, "C", {"zzq"});
    add<FakeD>(handlers, "D", {"zzq"}).made = key;
    const QString name = ctx.interfaces<Process::ProcessFactoryList>().get(key)->prettyName();
    QTemporaryDir dir;
    const QString file = make_file(dir.filePath("one.zzq"), "1");
    const int index = doc->commandStack().currentIndex();

    MenuDriver menus;
    menus.answer = [&](QMenu& m) {
      pres.setDisplayedInterval(&root);
      CHECK(!host);
      click(m, name);
    };
    QMimeData mime;
    host->on_drop({10., 10.}, with_files(mime, {file}));
    CHECK(menus.shown == 1);
    CHECK(!host);
    CHECK(nodal.nodes.empty());
    CHECK(doc->commandStack().currentIndex() == index);
  });
}

TEST_CASE("The box made for a dropped process keeps the name of a box", "[integration][drop]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    auto& scenario = score::test::base_scenario(*doc);
    Process::ProcessModel* proc{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      proc = m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Patternist::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(proc);
    auto& pres = rootScenarioPresenter(ctx, *doc, scenario);

    JSONReader r;
    r.stream.StartObject();
    Process::copyProcess(r, *proc);
    r.obj["Path"] = score::IDocument::path(*proc);
    r.obj["Duration"] = 4000.;
    r.stream.EndObject();
    QMimeData mime;
    mime.setData(score::mime::layerdata(), r.toByteArray());
    const auto before = scenario.intervals.size();
    sendDrop(pres, {300., 100.}, mime);
    REQUIRE(scenario.intervals.size() == before + 1);
    for(auto& box : scenario.intervals)
    {
      const auto name = box.metadata().getName();
      INFO(name.toStdString());
      CHECK(!name.isEmpty());
      CHECK(!name.startsWith('.'));
    }
  });
}
