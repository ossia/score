#pragma once

#include <QJsonObject>
#include <QString>

#include <stop_token>

namespace Library::ModelStore
{
struct Result
{
  QString path;
  QString error;
};
struct Plan
{
  qint64 logicalBytes{};
  qint64 cachedBytes{};
  qint64 networkBytes{};
  qint64 peakBytes{};
  QString error;
};

Plan plan(const QJsonObject& item, const QString& sourcePackages, const QString& libraryRoot,
          std::stop_token stop = {});
Plan repairPlan(const QJsonObject& item, const QString& sourcePackages, const QString& libraryRoot,
                std::stop_token stop = {});
Result install(const QJsonObject& item, const QString& sourcePackages, const QString& libraryRoot,
               std::stop_token stop = {}, qint64 maxNetworkBytes = -1);
Result existing(const QJsonObject& item, const QString& sourcePackages, std::stop_token stop = {});
Result verify(const QJsonObject& item, const QString& libraryRoot, std::stop_token stop = {});
Result repair(const QJsonObject& item, const QString& sourcePackages, const QString& libraryRoot,
              std::stop_token stop = {}, qint64 maxNetworkBytes = -1);
Result remove(const QJsonObject& item, const QString& libraryRoot);
Result recover(const QString& libraryRoot);

bool hasReceipt(const QJsonObject& item, const QString& libraryRoot);
QString installedPath(const QJsonObject& item, const QString& libraryRoot);
}
