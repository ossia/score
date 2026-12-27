#pragma once
#include <score/application/ApplicationContext.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>

#include <QString>

#include <catch2/catch_test_macros.hpp>

namespace score::test
{
//! Sounds, MIDI files and videos that are dropped are processes, without asking
inline void files_become_processes(const score::ApplicationContext& ctx)
{
  for(const auto& settings : ctx.allSettings())
    if(!qstrcmp(settings->metaObject()->className(), "Clips::Settings::Model"))
      REQUIRE(settings->setProperty("DroppedFiles", QStringLiteral("Process")));
}
}
