#include <Fx/Looper/TakeWriter.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/WavMetadata.hpp>
#include <Recording/Takes/WavStreamWriter.hpp>

#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_CASE(
    "Written loops retain their musical length on import", "[wav][looper][recording]")
{
  constexpr int rate = 48000;
  struct Take
  {
    int frames;
    int numerator, denominator;
    double quarters;
    uint32_t expectedBeats;
    double tempo{120.};
  };
  for(const Take take :
      {Take{84000, 7, 8, 3.5, 0},
       Take{84000, 7, 8, 4., 0},          // Already rounded before close.
       Take{68400, 4, 4, 2.375, 0, 100.}, // Manually stopped.
       Take{95999, 4, 4, 4., 0},          // One frame short.
       Take{96000, 4, 4, 4., 4}, Take{168000, 7, 8, 7., 7},
       Take{237526, 4, 4, 8., 8, 97.}})
  {
    CAPTURE(take.frames, take.quarters);
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const std::vector<float> samples(take.frames);
    const float* data[]{samples.data()};
    const auto check = [&](const QString& path) {
      CAPTURE(path.toStdString());
      const auto info = Media::probe(path);
      REQUIRE(info);
      REQUIRE(info->wav);
      CHECK(info->fileLength == take.frames);
      CHECK(info->wav->loop == true);
      CHECK(info->wav->numerator == take.numerator);
      CHECK(info->wav->denominator == take.denominator);
      CHECK(info->wav->beats == take.expectedBeats);
      REQUIRE(info->tempo);
      CHECK(info->wav->storedTempo == take.tempo);
      // A whole count can shift the effective tempo by half a frame.
      const double quarters = take.expectedBeats
                                  ? take.expectedBeats
                                  : take.frames * take.tempo / (60. * rate);
      CHECK(*info->tempo == Catch::Approx(60. * rate * quarters / take.frames));
      CHECK(
          info->duration().msec()
          == Catch::Approx(500. * quarters).epsilon(0.).margin(0.001));
    };

    Nodes::Looper::take_job job;
    job.writer = std::make_shared<Nodes::Looper::take_writer>();
    job.writer->folder = dir.path();
    job.writer->prefix = QStringLiteral("Looper");
    job.writer->extension = QStringLiteral("wav");
    job.channels = 1;
    job.rate = rate;
    job.frames = take.frames;
    job.tempo = take.tempo;
    job.meter_numerator = take.numerator;
    job.meter_denominator = take.denominator;
    REQUIRE(job.write(data));
    const auto legacy = [&](const QString& name) {
      if(take.expectedBeats || take.frames == 0)
        return;
      QFile source{name};
      REQUIRE(source.open(QIODevice::ReadOnly));
      auto bytes = source.readAll();
      const auto offset = bytes.indexOf("acid");
      REQUIRE(offset > 0);
      // Earlier releases rounded musical quarters in both writers.
      const auto beats = quint32(std::round(take.frames * take.tempo / (60. * rate)));
      qToLittleEndian(beats, bytes.data() + offset + 20);
      QFile copy{name + ".legacy.wav"};
      REQUIRE(copy.open(QIODevice::WriteOnly));
      REQUIRE(copy.write(bytes) == bytes.size());
      copy.close();
      const auto old = Media::probe(copy.fileName());
      REQUIRE(old);
      REQUIRE(old->tempo);
      CHECK(*old->tempo == Catch::Approx(take.tempo));
    };
    const auto loop = QString::fromStdString(job.writer->path(job.slot));
    check(loop);
    legacy(loop);

    const QString path = dir.filePath(QStringLiteral("recording.wav"));
    Recording::WavStreamWriter writer;
    REQUIRE(writer.open(
        path.toStdString(), 1, rate, Recording::WavStreamWriter::Format::Float32));
    REQUIRE(writer.write(data, take.frames));
    writer.setAcid({take.tempo, take.numerator, take.denominator, take.quarters, true});
    REQUIRE(writer.close());
    check(path);
    legacy(path);
  }
}
