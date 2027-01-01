#pragma once
#include <score_lib_base_export.h>

namespace score
{
// Only standalone score owns the process defaults, and only before Qt starts.
// Once Qt or plug-ins can have workers, pin numeric conversions on the calling
// thread instead. Embedded hosts and other threads never opt in.
class SCORE_LIB_BASE_EXPORT ApplicationLocale
{
public:
  ApplicationLocale();
  ~ApplicationLocale();
  ApplicationLocale(const ApplicationLocale&) = delete;
  ApplicationLocale& operator=(const ApplicationLocale&) = delete;

  void afterQt() const;
  static void restore() noexcept;
};

// A plug-in can switch the thread locale even on rejection or exception.
struct PluginLocaleGuard
{
  ~PluginLocaleGuard() { ApplicationLocale::restore(); }
};

template <typename F>
decltype(auto) invokePlugin(F&& callback)
{
  PluginLocaleGuard guard;
  return callback();
}
}
