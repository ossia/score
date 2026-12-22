// A Faust process removed while the document plays, before its execution
// component is collected: nothing reads the process any more.

#include <Faust/EffectModel.hpp>

#include <score_test/App.hpp>
#include <score_test/LivePlugin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_CASE("a Faust process removed while playing is not read any more",
    "[integration][execution][faust]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::test::live::options opt;
    opt.what
        = {Metadata<ConcreteKey_k, Faust::FaustEffectModel>::get(),
           {},
           QStringLiteral(
               "process = _ * hslider(\"gain\", 0.5, 0, 1, 0.01) : hbargraph(\"level\", 0, 1);")};
    opt.only = {"live-remove-before-gc"};

    std::vector<std::string> verdicts;
    score::test::live::recorder rec;
    rec.result = [&](std::string_view phase, std::string_view verdict,
                     std::string_view detail) {
      verdicts.push_back(std::string{verdict});
      UNSCOPED_INFO(phase << ": " << detail);
    };
    score::test::live::run(ctx, opt, rec);
    CHECK(verdicts == std::vector<std::string>{"ok"});
  });
}
