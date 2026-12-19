#define WIN32_LEAN_AND_MEAN
#include "launcher-defines.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <string_view>
#include <iostream>
#include <cctype>

// Everything that reaches Windows goes through the wide-character APIs: the
// ANSI ones would read the launcher's own path, and pass app-bin.exe's, in the
// ANSI code page, which cannot spell most non-ASCII folder names. The defines
// and the environment file are UTF-8.
static std::wstring widen(std::string_view s)
{
  std::wstring w;
  if(!s.empty())
  {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    w.resize(n);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
  }
  return w;
}

static std::string_view trim_sv(std::string_view s) 
{
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

static void parse_and_set_env(std::string_view env_text) {
    size_t pos = 0;
    while (pos < env_text.size()) 
    {
        size_t nl = env_text.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? env_text.substr(pos)
                                    : env_text.substr(pos, nl - pos);

        // Strip trailing CR if present (CRLF)
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);

        auto trimmed = trim_sv(line);

        // Skip empty lines and comments
        if (trimmed.empty() || trimmed.front() == '#' || trimmed.front() == ';') {
            pos = (nl == std::string_view::npos) ? env_text.size() : nl + 1;
            continue;
        }

        // Handle optional "export" prefix: must be followed by whitespace
        if (trimmed.size() >= 7 && trimmed.substr(0, 6) == "export"
            && std::isspace(static_cast<unsigned char>(trimmed[6]))) {
            trimmed.remove_prefix(6);
            trimmed = trim_sv(trimmed);
        }

        // Find '='
        auto eq = trimmed.find('=');
        if (eq == std::string_view::npos) {
            pos = (nl == std::string_view::npos) ? env_text.size() : nl + 1;
            continue;
        }

        auto name_sv = trim_sv(trimmed.substr(0, eq));
        auto value_sv = trim_sv(trimmed.substr(eq + 1));

        // Strip surrounding matching quotes (single or double)
        if (value_sv.size() >= 2) {
            char first = value_sv.front();
            char last = value_sv.back();
            if ((first == '"' && last == '"') || (first == '\'' && last == '\'')) {
                value_sv.remove_prefix(1);
                value_sv.remove_suffix(1);
            }
        }

        if (!name_sv.empty()) {
            std::string name{name_sv};
            std::string value{value_sv}; // empty string is allowed

            if (!SetEnvironmentVariableW(widen(name).c_str(), widen(value).c_str())) {
                DWORD err = GetLastError();
                std::cerr << "Failed to set env '" << name << "' -> '" << value
                          << "' (GetLastError=" << err << ")\n";
            }
        }

        pos = (nl == std::string_view::npos) ? env_text.size() : nl + 1;
    }
}

static int launch()
{
  // Get the directory where this executable is located
  std::wstring exe_path(32768, L'\0');
  exe_path.resize(GetModuleFileNameW(NULL, &exe_path[0], (DWORD)exe_path.size()));

  // Extract directory path
  std::wstring exe_dir = L".";
  if(const auto last_slash = exe_path.find_last_of(L'\\'); last_slash != std::wstring::npos)
    exe_dir = exe_path.substr(0, last_slash);

  // Build paths
  const std::wstring qml_import_path = exe_dir + L"\\qml";
  const std::wstring qml_path = qml_import_path + L"\\" + widen(MAIN_QML);

  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if(!argv)
    argc = 0;

  // --debug opens the score editor window alongside the custom UI
  const wchar_t* ui_flag = L"--ui";
  for(int i = 1; i < argc; i++)
  {
    if(wcscmp(argv[i], L"--debug") == 0)
      ui_flag = L"--ui-debug";
  }

  // Build command line
  std::wstring command_line
      = L"\"" + exe_dir + L"\\app-bin.exe\" " + ui_flag + L" \"" + qml_path + L"\"";

  if(HAS_AUTOPLAY)
  {
    command_line += L" --autoplay ";
  }
  // Add score file if present
  if(HAS_SCORE)
  {
    command_line += L" \"" + exe_dir + L"\\" + widen(SCORE_FILE) + L"\"";
  }

  // Add any additional command line arguments
  for(int i = 1; i < argc; i++)
  {
    if(wcscmp(argv[i], L"--debug") == 0)
      continue;
    command_line += L" \"";
    command_line += argv[i];
    command_line += L"\"";
  }
  if(argv)
    LocalFree(argv);

  // Setup environment for new process

  SetEnvironmentVariableW(L"QML2_IMPORT_PATH", qml_import_path.c_str());
  SetEnvironmentVariableW(
      L"SCORE_CUSTOM_APP_ORGANIZATION_NAME",
      widen(SCORE_CUSTOM_APP_ORGANIZATION_NAME).c_str());
  SetEnvironmentVariableW(
      L"SCORE_CUSTOM_APP_ORGANIZATION_DOMAIN",
      widen(SCORE_CUSTOM_APP_ORGANIZATION_DOMAIN).c_str());
  SetEnvironmentVariableW(
      L"SCORE_CUSTOM_APP_APPLICATION_NAME",
      widen(SCORE_CUSTOM_APP_APPLICATION_NAME).c_str());
  SetEnvironmentVariableW(
      L"SCORE_CUSTOM_APP_APPLICATION_VERSION",
      widen(SCORE_CUSTOM_APP_APPLICATION_VERSION).c_str());

  // app-bin.exe owns the windows: it takes this AppUserModelID so the taskbar and Start
  // menu see one app, and points the taskbar's relaunch command back at this launcher
  if(strlen(SCORE_CUSTOM_APP_USER_MODEL_ID) > 0 && !exe_path.empty()
     && exe_path.size() < 32768)
  {
    SetEnvironmentVariableW(
        L"SCORE_CUSTOM_APP_USER_MODEL_ID", widen(SCORE_CUSTOM_APP_USER_MODEL_ID).c_str());
    SetEnvironmentVariableW(L"SCORE_CUSTOM_APP_LAUNCHER", exe_path.c_str());
  }
 
  if(strlen(SCORE_ENVIRONMENT) > 0)
    parse_and_set_env(SCORE_ENVIRONMENT);

  // Create process
  STARTUPINFOW si;
  PROCESS_INFORMATION pi;

  ZeroMemory(&si, sizeof(si));
  si.cb = sizeof(si);
  ZeroMemory(&pi, sizeof(pi));

  // Launch the process
  if(!CreateProcessW(
         NULL,             // Application name (NULL = use command line)
         &command_line[0], // Command line, which CreateProcessW may modify
         NULL,             // Process security attributes
         NULL,             // Thread security attributes
         TRUE,             // Inherit handles
         0,                // Creation flags
         NULL,             // Environment
         exe_dir.c_str(),  // Current directory
         &si,              // Startup info
         &pi               // Process info
         ))
  {
    MessageBoxW(
        NULL, widen("Failed to launch " SCORE_CUSTOM_APP_APPLICATION_NAME).c_str(),
        L"Error", MB_OK | MB_ICONERROR);
    return 1;
  }

  // Wait for the process to complete
  WaitForSingleObject(pi.hProcess, INFINITE);

  // Get exit code
  DWORD exit_code = 0;
  GetExitCodeProcess(pi.hProcess, &exit_code);

  // Close handles
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);

  return (int)exit_code;
}

// The arguments are read from the UTF-16 command line in launch()
int main()
{
  return launch();
}

extern "C" int APIENTRY
WinMain(HINSTANCE, HINSTANCE, LPSTR /*cmdParamarg*/, int /* cmdShow */)
{
  return launch();
}
