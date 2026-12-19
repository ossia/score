#pragma once

// Paths travel through score as UTF-8 std::strings (QString::toStdString,
// toUtf8, ossia::get_exe_folder). On Windows the narrow Win32 / C runtime
// functions read a char string in the ANSI code page instead, which garbles any
// non-ASCII character and cannot spell most of them: these convert at the API
// boundary, so that a plug-in under e.g. C:\Users\<non-ASCII name>\ still loads.

#include <filesystem>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace score
{
#if defined(_WIN32)
inline std::wstring utf8_to_wide(std::string_view s)
{
  std::wstring w;
  if(!s.empty())
  {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    w.resize(n);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
  }
  return w;
}

inline std::string wide_to_utf8(std::wstring_view w)
{
  std::string s;
  if(!w.empty())
  {
    const int n = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    s.resize(n);
    WideCharToMultiByte(
        CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
  }
  return s;
}
#endif

//! A std::filesystem::path from a UTF-8 string, whatever the platform:
//! path(std::string) uses the ANSI code page on Windows
inline std::filesystem::path utf8_to_path(std::string_view s)
{
  return std::filesystem::path{
      std::u8string_view{reinterpret_cast<const char8_t*>(s.data()), s.size()}};
}
}
