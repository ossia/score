#include <score/tools/GainScale.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;

TEST_CASE("A gain on a scale in decibels", "[gain]")
{
  for(const double max_db : {0., 6.})
  {
    const score::GainScale scale{max_db};
    INFO("up to " << max_db << " dB");

    CHECK(scale.positionToGain(0.) == 0.);
    CHECK(scale.gainToPosition(0.) == 0.);
    CHECK(scale.gainToPosition(-1.) == 0.);
    CHECK(scale.gainToPosition(100.) == 1.);
    CHECK(
        scale.positionToGain(1.) == Approx(ossia::detail::DecibelsToLinearGain(max_db)));
    CHECK(scale.positionToGain(scale.unityPosition()) == Approx(1.));

    // -60 dB is still heard.
    const double quiet = ossia::detail::DecibelsToLinearGain(-60.);
    CHECK(scale.gainToPosition(quiet) > 0.);
    CHECK(scale.positionToGain(scale.gainToPosition(quiet)) == Approx(quiet));

    // Quieter than the scale, it can still be moved to silence.
    CHECK(scale.gainToPosition(1e-4) > 0.);
    CHECK(scale.gainToPosition(1e-4) < 1e-6);

    // The same distance for the same number of decibels.
    CHECK(
        scale.dbToPosition(-6.) - scale.dbToPosition(-12.)
        == Approx(scale.dbToPosition(-42.) - scale.dbToPosition(-48.)));
  }

  STATIC_REQUIRE(score::GainScale{}.unityPosition() == 1.);
  STATIC_REQUIRE(score::GainScale{6.}.unityPosition() < 1.);
}

TEST_CASE("A gain is written and read in decibels", "[gain]")
{
  CHECK(score::gainToText(1.) == "0.0 dB");
  CHECK(score::gainToText(0.999) == "0.0 dB");
  CHECK(score::gainToText(0.5) == "-6.0 dB");
  CHECK(score::gainToText(2.) == "6.0 dB");
  CHECK(score::gainToText(0.) == "-inf dB");

  const auto db = [](const char* text) {
    const auto gain = score::gainFromText(text);
    REQUIRE(gain);
    return ossia::detail::LinearGainToDecibels(*gain);
  };
  CHECK(db("-6") == Approx(-6.));
  CHECK(db("+6") == Approx(6.));
  CHECK(db("-1,5") == Approx(-1.5));
  CHECK(db("-1.5") == Approx(-1.5));
  CHECK(db(" -6 dB ") == Approx(-6.));
  CHECK(db("-6db") == Approx(-6.));
  CHECK(db("-60") == Approx(-60.));

  CHECK(score::gainFromText("-inf") == 0.);
  CHECK(score::gainFromText("-inf dB") == 0.);
  CHECK(score::gainFromText("-80") == 0.);

  for(const char* wrong : {"", "dB", "-", "six", "inf", "nan", "1.2.3", "-6 dBdB"})
  {
    INFO(wrong);
    CHECK(!score::gainFromText(wrong));
  }
}
