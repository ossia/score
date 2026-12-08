#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/dummy_protocol.hpp>

#include <catch2/catch_all.hpp>

#include <memory>

TEST_CASE("make_audio_engine builds the requested back-end", "[audio]")
{
  int inputs = 2, outputs = 2, rate = 44100, bs = 256;
  std::unique_ptr<ossia::audio_engine> e{
      ossia::make_audio_engine("Dummy", "test", "", "", inputs, outputs, rate, bs)};
  REQUIRE(e);
  CHECK(dynamic_cast<ossia::dummy_engine*>(e.get()));
  CHECK(rate == 44100);
  CHECK(bs == 256);
  e->stop();
}

TEST_CASE("the dummy engine reports its format through audio_engine", "[audio]")
{
  ossia::dummy_engine e{96000, 128};
  const ossia::audio_engine& base = e;
  CHECK(base.effective_sample_rate == 96000);
  CHECK(base.effective_buffer_size == 128);
  e.stop();
}
