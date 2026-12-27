#pragma once

#include <QCoreApplication>
#include <QSettings>
#include <QString>

// 跟随 MO2 管理器的界面语言：先看已安装的 QTranslator，再回退到实例 ini。
inline bool nscUiChinese()
{
  const QString data = QCoreApplication::translate("MainWindow", "Data");
  if (data != QLatin1String("Data")) return true;

  QSettings reg(
      QStringLiteral("HKEY_CURRENT_USER\\Software\\Mod Organizer Team\\Mod Organizer"),
      QSettings::NativeFormat);
  const QString instance = reg.value(QStringLiteral("CurrentInstance")).toString();
  if (instance.isEmpty()) return false;
  const QString iniPath = qEnvironmentVariable("LOCALAPPDATA") +
                          QStringLiteral("/ModOrganizer/") + instance +
                          QStringLiteral("/ModOrganizer.ini");
  const QSettings ini(iniPath, QSettings::IniFormat);
  return ini.value(QStringLiteral("Settings/language"))
      .toString()
      .startsWith(QStringLiteral("zh"), Qt::CaseInsensitive);
}

inline QString nscTabLabel()
{
  return nscUiChinese() ? QStringLiteral("内容") : QStringLiteral("Contents");
}

inline QString nscTr(const char* zh, const char* en)
{
  return QString::fromUtf8(nscUiChinese() ? zh : en);
}
