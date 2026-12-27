#pragma once

// Two saved documents whose sounds have the same names and are not the same.

#include <score_test/Project.hpp>

#include <Process/Process.hpp>

#include <QTemporaryDir>

namespace score::test
{
struct TwoProjects
{
  QTemporaryDir dir;
  //! In both of them
  static inline const QString sound = QStringLiteral("<PROJECT>:samples/drums.wav");

  TwoProjects()
  {
    write_wav(file("a"), 0.1, 0x11);
    write_wav(file("b"), 0.2, 0x22);
  }

  QString file(const char* project) const
  {
    return QFileInfo{dir.path()}.canonicalFilePath() + '/' + project
           + "/samples/drums.wav";
  }

  void move(score::Document& doc, const char* project) const
  {
    doc.metadata().setFileName(dir.filePath(QString{project} + "/piece.score"));
  }

  //! Of the sounds in an object, as they are stored
  static QStringList files(const QObject& in)
  {
    QStringList res;
    for(auto p : in.findChildren<Process::ProcessModel*>())
      if(auto file = file_control(*p); file && !control_string(*file).isEmpty())
        res.push_back(control_string(*file));
    res.sort();
    return res;
  }

  static void add(score::Document& doc, Scenario::IntervalModel& in)
  {
    CommandDispatcher<>{doc.context().commandStack}.submit(
        new Scenario::Command::AddOnlyProcessToInterval{
            in, UuidKey<Process::ProcessModel>::fromString(sound_process_uuid), sound,
            QPointF{}});
    REQUIRE(files(in) == QStringList{sound});
  }
};
}
