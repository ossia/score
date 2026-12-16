#pragma once
#include <score/tools/Version.hpp>

#include <QString>
#include <QStringList>

#include <score_lib_base_export.h>
namespace score
{
/**
 * @brief The version as shown to users.
 *
 * "3.8.2" for a release build, "3.8.2+42" for a master build 42 commits after
 * the release, "3.8.2+42 (branch @ commit)" for a build from another branch.
 */
SCORE_LIB_BASE_EXPORT QString displayedVersion();

/**
 * @brief Load-time settings
 *
 * Core application settings that are set on the command line.
 * The actual options names are given in the ApplicationSettings::parse
 * implementation.
 */
struct SCORE_LIB_BASE_EXPORT ApplicationSettings
{
  //! If true, will ask the user if he wants to restore upon loading.
  bool tryToRestore = true;

  //! Force restoring last session, mainly useful for debugging
  bool forceRestore = false;

  //! A --script was given. Parsed by the JS plug-in, but needed here as the
  //! start screen is decided before plug-ins load.
  bool hasScript = false;

  //! If true, will show the GUI upon loading.
  bool gui = true;

  //! If true, try to use opengl for rendering.
  bool opengl = true;

  //! If true, will start playing after loading the scenarios
  bool autoplay = false;

  //! GUI will use not pre-rendered pixmaps whenever possible. Pixmaps are faster but looks pixelated when zooming.
  bool vector_gui = true;

  //! The version of the base score framework's JSON save file.
  //! 5: an address can carry an anchor to a document object
  score::Version saveFormatVersion{5};

  //! List of scenarios that should be loaded
  QStringList loadList;

  //! UI file to be loaded
  QString ui;

  //! Seconds to wait after loading, before playing and before running any
  //! --script (--wait-autoplay, formerly --wait)
  int waitAfterLoad = 0;

  //! Seconds to wait before loading the documents (--wait-load)
  int waitBeforeLoad = 0;

  //! Complete list of arguments passed to parse
  QStringList arguments;

  //! UI event processing rate in ms (used for plug-in gui updates, etc)
  int uiEventRate = 64;

  //! Parse the arguments.
  void parse(QStringList args, int& argc, char** argv);
};

SCORE_LIB_BASE_EXPORT
void setQApplicationMetadata();

//! With SCORE_CUSTOM_APP_SETTINGS_PATH set, the settings are ini files under
//! that folder on every platform, instead of the native store of the
//! application name (preferences domain, registry).
SCORE_LIB_BASE_EXPORT
void setSettingsPathFromEnvironment();

//! The library root of an installation that never stored one:
//! SCORE_CUSTOM_APP_LIBRARY_PATH, or the folder of the application in the
//! user's documents. Empty without a documents folder.
SCORE_LIB_BASE_EXPORT
QString defaultLibraryRootPath();
}
