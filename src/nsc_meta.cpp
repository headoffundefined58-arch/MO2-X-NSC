#include "nsc_meta.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileInfoList>
#include <QMap>
#include <QSaveFile>
#include <QSet>
#include <QStringList>
#include <QTextStream>

#include <algorithm>

namespace nsc {
namespace {

// 已知内容目录名：搜索 mod_config.ini / mod_icon.png 时不再往下钻。
const QSet<QString>& knownDirs()
{
  static const QSet<QString> names{
      QStringLiteral("spc"),      QStringLiteral("spcload"),
      QStringLiteral("ui"),       QStringLiteral("sound"),
      QStringLiteral("data"),     QStringLiteral("data_win32"),
      QStringLiteral("resources"), QStringLiteral("files"),
      QStringLiteral("characters"), QStringLiteral("models"),
      QStringLiteral("message"),  QStringLiteral("duel"),
      QStringLiteral("sim"),      QStringLiteral("system"),
      QStringLiteral("rpg"),      QStringLiteral("flash"),
      QStringLiteral("script"),   QStringLiteral("movie"),
      QStringLiteral("music"),    QStringLiteral("gamedata")};
  return names;
}

bool isReserved(const QString& name)
{
  const QString n = name.toLower();
  return n == QStringLiteral(".workbuddy") || n == QStringLiteral("__pycache__") ||
         n == QStringLiteral("backup") || n == QStringLiteral("_trash");
}

/// 在 dir 自身或浅层（最多 depth 层）子目录里按文件名查找，返回完整路径。
QString findShallow(const QString& dir, const QString& fileName, int depth)
{
  if (depth < 0 || !QFileInfo(dir).isDir()) {
    return QString();
  }
  const QString direct = dir + QLatin1Char('/') + fileName;
  if (QFileInfo::exists(direct)) {
    return direct;
  }
  if (depth == 0) {
    return QString();
  }
  const QFileInfoList subs = QDir(dir).entryInfoList(
      QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo& s : subs) {
    const QString name = s.fileName().toLower();
    if (isReserved(name) || knownDirs().contains(name)) {
      continue;
    }
    const QString found = findShallow(s.absoluteFilePath(), fileName, depth - 1);
    if (!found.isEmpty()) {
      return found;
    }
  }
  return QString();
}

/// 解析 INI：只取 [ModManager] 段下的 key=value，大小写不敏感，值去两端空白。
QMap<QString, QString> readSection(const QString& path, const QString& wanted)
{
  QMap<QString, QString> out;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return out;
  }
  QString section;
  while (!f.atEnd()) {
    const QString raw = QString::fromUtf8(f.readLine());
    const QString line = raw.trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char(';')) ||
        line.startsWith(QLatin1Char('#'))) {
      continue;
    }
    if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
      section = line.mid(1, line.size() - 2).trimmed();
      continue;
    }
    if (section.compare(wanted, Qt::CaseInsensitive) != 0) {
      continue;
    }
    const int eq = line.indexOf(QLatin1Char('='));
    if (eq < 0) {
      continue;
    }
    const QString key = line.left(eq).trimmed();
    const QString value = line.mid(eq + 1).trimmed();
    out.insert(key.toLower(), value);
  }
  return out;
}

QString valueOf(const QMap<QString, QString>& map, const QString& key)
{
  auto it = map.constFind(key.toLower());
  return it == map.constEnd() ? QString() : it.value();
}

}  // namespace

bool readModInfo(const QString& modDir, ModInfo& out)
{
  const QString config = findShallow(modDir, QStringLiteral("mod_config.ini"), 3);
  if (config.isEmpty()) {
    return false;
  }
  const QMap<QString, QString> kv = readSection(config, QStringLiteral("ModManager"));
  if (kv.isEmpty()) {
    return false;
  }

  ModInfo info;
  info.name = valueOf(kv, QStringLiteral("ModName"));
  info.description = valueOf(kv, QStringLiteral("Description"));
  info.author = valueOf(kv, QStringLiteral("Author"));
  info.lastUpdate = valueOf(kv, QStringLiteral("LastUpdate"));
  info.version = valueOf(kv, QStringLiteral("Version"));
  info.game = valueOf(kv, QStringLiteral("Game"));
  const QString enable = valueOf(kv, QStringLiteral("EnableMod")).toLower();
  info.enable = enable.isEmpty() || enable == QStringLiteral("true") ||
                enable == QStringLiteral("1");
  if (!info.valid()) {
    return false;
  }
  out = info;
  return true;
}

bool writeMo2Meta(const QString& modDir, const ModInfo& info)
{
  const QString metaPath = modDir + QLatin1Char('/') + QStringLiteral("meta.ini");
  QString text;
  QFile rf(metaPath);
  if (rf.open(QIODevice::ReadOnly | QIODevice::Text)) {
    text = QString::fromUtf8(rf.readAll());
    rf.close();
  }
  if (text.isEmpty()) {
    text = QStringLiteral("[General]\n");
  }
  if (!text.contains(QStringLiteral("[General]"), Qt::CaseInsensitive)) {
    text.prepend(QStringLiteral("[General]\n"));
  }

  QString notes;
  if (!info.author.isEmpty()) {
    notes += QStringLiteral("作者: ") + info.author;
  }
  if (!info.lastUpdate.isEmpty()) {
    if (!notes.isEmpty()) {
      notes += QStringLiteral("\\n");
    }
    notes += QStringLiteral("更新: ") + info.lastUpdate;
  }
  if (!info.description.isEmpty()) {
    if (!notes.isEmpty()) {
      notes += QStringLiteral("\\n");
    }
    notes += info.description;
  }

  QMap<QString, QString> values;
  values.insert(QStringLiteral("version"), info.version);
  values.insert(QStringLiteral("notes"), notes);
  values.insert(QStringLiteral("nexusDescription"), info.description);
  if (!info.name.isEmpty()) {
    values.insert(QStringLiteral("nexusName"), info.name);
  }

  // 逐行替换；保留 meta.ini 里 MO2 自己写的其它字段与段落。
  QStringList lines = text.split(QLatin1Char('\n'));
  QSet<QString> seen;
  for (int i = 0; i < lines.size(); ++i) {
    const QString key = lines.at(i).section(QLatin1Char('='), 0, 0).trimmed();
    if (values.contains(key)) {
      lines[i] = key + QLatin1Char('=') + values.value(key);
      seen.insert(key);
    }
  }
  for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
    if (!seen.contains(it.key())) {
      lines.append(it.key() + QLatin1Char('=') + it.value());
    }
  }
  const QString updated = lines.join(QLatin1Char('\n'));
  if (updated == text) {
    return false;
  }

  QSaveFile sf(metaPath);
  if (!sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
    return false;
  }
  sf.write(updated.toUtf8());
  return sf.commit();
}

bool ensureThumbnail(const QString& modDir)
{
  const QString thumb = modDir + QLatin1Char('/') + QStringLiteral("thumbnail.png");
  if (QFileInfo::exists(thumb)) {
    return false;  // 用户可能已自定义封面，不覆盖
  }
  const QString icon = findShallow(modDir, QStringLiteral("mod_icon.png"), 3);
  if (icon.isEmpty()) {
    return false;
  }
  return QFile::copy(icon, thumb);
}

QStringList applyMetadata(const QString& modDir)
{
  QStringList actions;
  ModInfo info;
  if (!readModInfo(modDir, info)) {
    return actions;
  }
  actions.append(QStringLiteral("meta: %1 by %2 (v%3)")
                     .arg(info.name, info.author.isEmpty() ? QStringLiteral("?") : info.author,
                          info.version.isEmpty() ? QStringLiteral("?") : info.version));
  if (writeMo2Meta(modDir, info)) {
    actions.append(QStringLiteral("meta.ini <- mod_config.ini"));
  }
  if (ensureThumbnail(modDir)) {
    actions.append(QStringLiteral("thumbnail.png <- mod_icon.png"));
  }
  return actions;
}

}  // namespace nsc
