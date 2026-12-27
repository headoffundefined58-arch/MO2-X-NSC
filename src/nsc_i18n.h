#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QString>
#include <QTranslator>

// 与 MO2 管理器界面语言严格同步：先看已加载的 QTranslator（最权威），
// 再看 MO2 自身可翻译字符串，最后回退到最近活动的实例 ini。
inline bool nscUiChinese()
{
  auto hasCjk = [](const QString& s) {
    for (QChar c : s) {
      if (c.unicode() >= 0x4E00 && c.unicode() <= 0x9FFF) return true;
    }
    return false;
  };
  const auto translators = QCoreApplication::translators();
  for (const QTranslator* t : translators) {
    if (hasCjk(t->translate("MainWindow", "Settings")) ||
        hasCjk(t->translate("MainWindow", "Data")) ||
        hasCjk(t->translate("MainWindow", "Saves"))) {
      return true;
    }
  }

  // MO2 的中文 .qm 会翻译 Settings 等常见词（不必限定 context）。
  if (hasCjk(QCoreApplication::translate("MainWindow", "Settings"))) {
    return true;
  }

  const QString root = qEnvironmentVariable("LOCALAPPDATA") +
                       QStringLiteral("/ModOrganizer");
  QDir dir(root);
  QString newestIni;
  qint64 newest = -1;
  for (const QFileInfo& sub : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
    const QFileInfo ini(sub.absoluteFilePath() + QStringLiteral("/ModOrganizer.ini"));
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
