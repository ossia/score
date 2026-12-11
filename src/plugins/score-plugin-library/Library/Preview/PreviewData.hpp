#pragma once
#include <QImage>
#include <QStringList>

namespace Library::Preview
{
struct Result
{
  QString description;
  QImage image;
  QList<QImage> excerpt;
  QStringList companions;
  QString blocker;
};
}
