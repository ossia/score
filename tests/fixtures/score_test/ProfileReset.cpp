// Linked into every test executable by score_add_test(): empties the settings
// profile, the cache and the default library ctest gave this test (SCORE_TEST_PROFILE, cmake/ScoreTests.cmake)
// before main(), so that every run starts from the defaults. The variable is
// then unset: the processes the test spawns share its profile.

#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace
{
struct profile_reset
{
  profile_reset()
  {
#if defined(_WIN32)
    const wchar_t* env = _wgetenv(L"SCORE_TEST_PROFILE");
#else
    const char* env = std::getenv("SCORE_TEST_PROFILE");
#endif
    if(!env || !*env)
      return;

    const std::filesystem::path profile{env};
#if defined(_WIN32)
    _wputenv_s(L"SCORE_TEST_PROFILE", L"");
#else
    unsetenv("SCORE_TEST_PROFILE");
#endif

    for(const char* sub : {"config", "data", "library", "cache"})
    {
      std::error_code ec;
      std::filesystem::remove_all(profile / sub, ec);
      std::filesystem::create_directories(profile / sub, ec);
    }
  }
} const reset;
}
