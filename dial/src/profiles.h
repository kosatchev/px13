#pragma once
#include "dial.h"
namespace Profiles {
constexpr int limit=32, maxBytes=65536;
QString normalize(QString id);
bool validId(const QString &id);
bool valid(const Settings &s);
QByteArray saveApps(const Settings &s);
bool loadApps(Settings &s,const QByteArray &data);
QByteArray serialize(const Settings &s);
bool parse(Settings &s,const QByteArray &data);
}
