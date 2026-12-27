#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QString>

// 与 MO2 管理器界面语言同步：先看 MO2 已加载翻译后的字符串是否含中文，
// 再回退到最近活动的实例 ini（MO2 启动时会更新该 ini 的 mtime）。
inline bool nscUiChinese()
{
  auto hasCjk = [](const QString& s) {
    for (QChar c : s) {
      if (c.unicode() >= 0x4E00 && c.unicode() <= 0x9FFF) return true;
    }
    return false;
  };
  for (const char* ctx : {"MainWindow", "SettingsDialog", "ModListView"}) {
    if (hasCjk(QCoreApplication::translate(ctx, "Settings")) ||
        hasCjk(QCoreApplication::translate(ctx, "Data")) ||
        hasCjk(QCoreApplication::translate(ctx, "Saves"))) {
      return true;
    }
  }

  const QString root = qEnvironmentVariable("LOCALAPPDATA") +
                       QStringLiteral("/ModOrganizer");
  QDir dir(root);
  QString newestIni;
  qint64 newest = -1;
  for (const QFileInfo& sub :
       dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
    const QFileInfo ini(sub.absoluteFilePath() +
                        QStringLiteral("/ModOrganizer.ini"));
    if (!ini.isFile()) continue;
    const qint64 t = ini.lastModified().toMSecsSinceEpoch();
    if (t > newest) {
      newest = t;
      newestIni = ini.absoluteFilePath();
    }
  }
  if (!newestIni.isEmpty()) {
    const QSettings ini(newestIni, QSettings::IniFormat);
    const QString lang = ini.value(QStringLiteral("Settings/language")).toString();
    if (lang.startsWith(QStringLiteral("zh"), Qt::CaseInsensitive)) return true;
  }
  return false;
}

inline QString nscTabLabel()
{
  return nscUiChinese() ? QStringLiteral("内容") : QStringLiteral("Contents");
}

inline QString nscTr(const char* zh, const char* en)
{
  return QString::fromUtf8(nscUiChinese() ? zh : en);
}
