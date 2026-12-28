#include "ApplicationLocale.hpp"

#include <QByteArray>
#include <QLocale>

#include <clocale>

#if defined(__APPLE__)
#include <xlocale.h>
#endif
#if defined(Q_OS_UNIX) && !defined(__EMSCRIPTEN__)
#include <langinfo.h>
#endif

namespace score
{
namespace
{
#if defined(LC_NUMERIC_MASK) && defined(LC_GLOBAL_LOCALE) && !defined(__EMSCRIPTEN__)
thread_local locale_t numericLocale{};
thread_local locale_t previousLocale{};
#elif defined(_WIN32) && defined(_ENABLE_PER_THREAD_LOCALE)
thread_local int previousMode{};
#endif
}

ApplicationLocale::ApplicationLocale()
{
#if defined(Q_OS_UNIX) && !defined(__EMSCRIPTEN__)
  // LANG=C alone selects ASCII. Keep the desktop's UTF-8 locale (and the
  // territory used by QLocale::system for keyboard shortcuts) where possible.
  const auto all = qgetenv("LC_ALL");
  if(!all.isEmpty())
    qputenv("LC_MESSAGES", all);
  else if(qEnvironmentVariableIsEmpty("LC_MESSAGES"))
    qputenv("LC_MESSAGES", qgetenv("LANG"));

  const char* ctype = std::setlocale(LC_CTYPE, "");
  if(!ctype || qstricmp(nl_langinfo(CODESET), "UTF-8") != 0)
  {
    ctype = std::setlocale(LC_CTYPE, "C.UTF-8");
    if(!ctype)
      ctype = std::setlocale(LC_CTYPE, "en_US.UTF-8");
  }
  if(ctype)
    qputenv("LC_CTYPE", ctype);
#elif defined(_WIN32)
  std::setlocale(LC_CTYPE, ".UTF-8");
#endif

  // Qt calls setlocale(LC_ALL, ""). LC_ALL takes precedence even over an
  // explicit LC_NUMERIC, so establish the worker default before Qt starts.
  qunsetenv("LC_ALL");
  qputenv("LANG", "C");
  qputenv("LC_NUMERIC", "C");
  std::setlocale(LC_NUMERIC, "C");
  QLocale::setDefault(QLocale::c());
}

void ApplicationLocale::afterQt() const
{
#if defined(LC_NUMERIC_MASK) && defined(LC_GLOBAL_LOCALE) && !defined(__EMSCRIPTEN__)
  if(numericLocale)
    return;

  // Keep Qt's character handling. newlocale consumes its base on success.
  if(auto base = duplocale(LC_GLOBAL_LOCALE))
  {
    numericLocale = newlocale(LC_NUMERIC_MASK, "C", base);
    if(numericLocale)
      previousLocale = uselocale(numericLocale);
    else
      freelocale(base);
  }
#elif defined(_WIN32) && defined(_ENABLE_PER_THREAD_LOCALE)
  if(!previousMode)
    previousMode = _configthreadlocale(_ENABLE_PER_THREAD_LOCALE);
  restore();
#endif
}

void ApplicationLocale::restore() noexcept
{
#if defined(LC_NUMERIC_MASK) && defined(LC_GLOBAL_LOCALE) && !defined(__EMSCRIPTEN__)
  if(numericLocale)
    uselocale(numericLocale);
#elif defined(_WIN32) && defined(_ENABLE_PER_THREAD_LOCALE)
  if(previousMode > 0 && _configthreadlocale(_ENABLE_PER_THREAD_LOCALE) != -1)
    std::setlocale(LC_NUMERIC, "C");
#endif
}

ApplicationLocale::~ApplicationLocale()
{
#if defined(LC_NUMERIC_MASK) && defined(LC_GLOBAL_LOCALE) && !defined(__EMSCRIPTEN__)
  if(numericLocale)
  {
    uselocale(previousLocale);
    freelocale(numericLocale);
    numericLocale = nullptr;
  }
#elif defined(_WIN32) && defined(_ENABLE_PER_THREAD_LOCALE)
  if(previousMode > 0)
    _configthreadlocale(previousMode);
  previousMode = 0;
#endif
}
}
