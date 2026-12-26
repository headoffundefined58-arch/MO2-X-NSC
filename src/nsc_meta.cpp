#include "nsc_meta.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFileInfoList>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSaveFile>
#include <QSet>
#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <QByteArrayView>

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

/// 画廊展示图：根目录或浅层子目录（最多 depth 层）里的 *.png / *.jpg / *.jpeg。
/// 跳过 knownDirs（数据目录）和 reserved 目录，避免把游戏素材当预览图。
static void collectShallowImages(const QString& dir, int depth, QStringList& out)
{
  if (depth < 0 || !QFileInfo(dir).isDir()) {
    return;
  }
  const QDir d(dir);
  const QStringList names =
      d.entryList(QStringList{QStringLiteral("*.png"), QStringLiteral("*.jpg"),
                              QStringLiteral("*.jpeg")},
                  QDir::Files | QDir::Readable, QDir::Name);
  for (const QString& name : names) {
    out.append(d.absoluteFilePath(name));
  }
  if (depth == 0) {
    return;
  }
  const QFileInfoList subs =
      d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo& s : subs) {
    const QString n = s.fileName().toLower();
    if (isReserved(n) || knownDirs().contains(n)) {
      continue;
    }
    collectShallowImages(s.absoluteFilePath(), depth - 1, out);
  }
}

static QStringList collectGalleryImages(const QString& modDir)
{
  QStringList out;
  QSet<QString> seen;  // 缓存里按文件名存放，浅层同名只取第一个。
  collectShallowImages(modDir, 3, out);
  QStringList unique;
  for (const QString& p : out) {
    const QString key = QFileInfo(p).fileName().toLower();
    if (!seen.contains(key)) {
      seen.insert(key);
      unique.append(p);
    }
  }
  return unique;
}

/// 严格 UTF-8 校验：返回 true 表示 ba 是合法 UTF-8（无残缺字节）。
static bool isValidUtf8(const QByteArray& ba)
{
  const unsigned char* p = reinterpret_cast<const unsigned char*>(ba.constData());
  int i = 0;
  const int n = ba.size();
  while (i < n) {
    const unsigned char c = p[i];
    if (c < 0x80) { ++i; continue; }
    int need = 0;
    unsigned int cp = 0;
    if ((c & 0xE0) == 0xC0) { need = 1; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { need = 2; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { need = 3; cp = c & 0x07; }
    else return false;
    if (i + need >= n) return false;
    for (int k = 1; k <= need; ++k) {
      const unsigned char cc = p[i + k];
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    // 拒绝过长编码 / 代理区 / 超出 Unicode
    if (need == 1 && cp < 0x80) return false;
    if (need == 2 && cp < 0x800) return false;
    if (need == 3 && cp < 0x10000) return false;
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += need + 1;
  }
  return true;
}

/// 按编码探测解码：UTF-8 合法则用 UTF-8，否则回退 GBK（中文 mod_config.ini 常见）。
static QString decodeIni(const QByteArray& ba)
{
  if (isValidUtf8(ba)) return QString::fromUtf8(ba);
#if defined(Q_OS_WIN)
  return QString::fromLocal8Bit(ba);  // Windows 简体中文 locale = GBK
#else
  return QString::fromUtf8(ba);
#endif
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
    const QString raw = decodeIni(f.readLine());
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

QStringList shallowGalleryImages(const QString& modDir)
{
  return collectGalleryImages(modDir);
}

bool readModInfo(const QString& modDir, ModInfo& out)
{
  QString config = findShallow(modDir, QStringLiteral("mod_config.ini"), 3);
  if (config.isEmpty()) {
    // 舞台模组：作者可能只带 stage_config.ini，[ModManager] 段格式相同。
    config = findShallow(modDir, QStringLiteral("stage_config.ini"), 3);
  }
  if (config.isEmpty()) {
    // 回退：读浅层 *.json（nsc_mod.json / info.json 等）作为介绍来源。
    QDirIterator it(modDir, QStringList{QStringLiteral("*.json")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString j = it.next();
      const QString rel = QDir(modDir).relativeFilePath(j);
      if (rel.count(QLatin1Char('/')) > 1) {
        continue;
      }
      QFile f(j);
      if (!f.open(QIODevice::ReadOnly)) {
        continue;
      }
      const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
      f.close();
      ModInfo ji;
      ji.name = o.value(QStringLiteral("name")).toString();
      ji.description = o.value(QStringLiteral("description")).toString();
      ji.author = o.value(QStringLiteral("author")).toString();
      ji.version = o.value(QStringLiteral("version")).toString();
      if (ji.valid()) {
        out = ji;
        return true;
      }
    }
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
    text = decodeIni(rf.readAll());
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
  return actions;
}

// ---------------------------------------------------------------------------
// 画廊缓存：安装时把「介绍 + 展示图片」移入 plugins/nsc_gallery_cache/<模组名>/。
// 展示图片包括 *.png / *.jpg / *.jpeg，保持原名；不生成 thumbnail.png。
// 只处理展示资产，不碰任何游戏数据目录，也不碰 nsc_mod.json。
// ---------------------------------------------------------------------------

QString galleryCacheRoot()
{
  return QCoreApplication::applicationDirPath() +
         QStringLiteral("/plugins/nsc_gallery_cache");
}

/// cache 目录名：模组目录名里对文件系统非法的字符替换成 '_'。
static QString cacheKey(const QString& modName)
{
  QString out = modName;
  for (const QChar c : {QChar('/'), QChar('\\'), QChar(':'), QChar('*'),
                        QChar('?'), QChar('"'), QChar('<'), QChar('>'), QChar('|')}) {
    out.replace(c, QLatin1Char('_'));
  }
  out = out.trimmed();
  return out.isEmpty() ? QStringLiteral("mod") : out;
}

/// 真·移入 cache：检测到的 mod_config.ini / mod_icon.png 等展示资产
/// 从模组目录移动到 cache，源目录不再保留（用户明确要求"移入"而非复制）。
/// 同盘 rename；跨盘 copy 后删除源。目标已存在时先覆盖。
static bool moveIntoCache(const QString& src, const QString& dst)
{
  const QFileInfo si(src);
  if (!si.exists() || !si.isFile() || si.size() <= 0) {
    return false;
  }
  if (src == dst) {
    return true;
  }
  QFile::remove(dst);
  if (QFile::rename(src, dst)) {
    return QFileInfo::exists(dst);
  }
  if (!QFile::copy(src, dst)) {
    return false;
  }
  QFile::remove(src);
  const QFileInfo di(dst);
  return di.exists() && di.isFile() && di.size() == si.size() && di.size() > 0;
}

QStringList harvestGalleryAssets(const QString& modDir)
{
  QStringList actions;
  const QString modName = QFileInfo(modDir).fileName();
  if (modName.isEmpty() || !QFileInfo(modDir).isDir()) {
    return actions;
  }
  const QString cacheDir = galleryCacheRoot() + QLatin1Char('/') + cacheKey(modName);
  QDir().mkpath(cacheDir);

  // 介绍：优先 mod_config.ini，其次任意浅层 *.json（如 nsc_mod.json / info.json）。
  const QString cfg = findShallow(modDir, QStringLiteral("mod_config.ini"), 3);
  if (!cfg.isEmpty() &&
      moveIntoCache(cfg, cacheDir + QStringLiteral("/mod_config.ini"))) {
    actions.append(QStringLiteral("gallery: moved mod_config.ini"));
  }
  if (!QFileInfo::exists(cacheDir + QStringLiteral("/mod_config.ini"))) {
    // 没有 ini 时，找模组根/浅层的介绍 json 并搬入，保持原名。
    QDirIterator it(modDir, QStringList{QStringLiteral("*.json")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString j = it.next();
      // nsc_mod.json 是模组加载判据（kind:add / needsCpk 等），绝不能搬走。
      // 移走会让 ADD 在禁用→启用后失去加载方式 → 选人闪退。
      if (QFileInfo(j).fileName().compare(QStringLiteral("nsc_mod.json"),
                                          Qt::CaseInsensitive) == 0) {
        continue;
      }
      const QString rel = QDir(modDir).relativeFilePath(j);
      // 只取浅层（不含 '/' 或仅 1 层），跳过深层游戏数据。
      if (rel.count(QLatin1Char('/')) > 1) {
        continue;
      }
      bool inData = false;
      for (const QString& seg : rel.split(QLatin1Char('/'))) {
        if (knownDirs().contains(seg.toLower())) {
          inData = true;
          break;
        }
      }
      if (inData) {
        continue;
      }
      if (moveIntoCache(j, cacheDir + QLatin1Char('/') + QFileInfo(j).fileName())) {
        actions.append(QStringLiteral("gallery: moved ") + QFileInfo(j).fileName());
      }
    }
  }

  // 展示图片：*.png / *.jpg / *.jpeg，全部按原名移入 cache。
  // 不生成/复制 thumbnail.png；不碰 nsc_mod.json。
  for (const QString& imgSrc : shallowGalleryImages(modDir)) {
    const QString name = QFileInfo(imgSrc).fileName();
    if (moveIntoCache(imgSrc, cacheDir + QLatin1Char('/') + name)) {
      actions.append(QStringLiteral("gallery: moved ") + name);
    }
  }
  return actions;
}

QStringList syncGalleryCacheFolders(const QString& modsDir)
{
  QStringList actions;
  const QString root = galleryCacheRoot();
  if (!QFileInfo(root).isDir()) {
    return actions;
  }

  // 1) 以 mods/ 下实际安装的模组为准：每个模组一个同名缓存文件夹（空的也建）。
  QSet<QString> liveKeys;
  QDirIterator mods(modsDir, QDir::Dirs | QDir::NoDotAndDotDot,
                    QDirIterator::NoIteratorFlags);
  while (mods.hasNext()) {
    const QString key = cacheKey(QFileInfo(mods.next()).fileName());
    liveKeys.insert(key);
    const QString dir = root + QLatin1Char('/') + key;
    if (!QFileInfo(dir).isDir() && QDir().mkpath(dir)) {
      actions.append(QStringLiteral("gallery cache folder created: ") + key);
    }
  }

  // 2) 孤儿缓存文件夹：模组已卸载/改名，缓存同样删除，保持与 modlist 严格同步。
  QDirIterator caches(root, QDir::Dirs | QDir::NoDotAndDotDot,
                      QDirIterator::NoIteratorFlags);
  while (caches.hasNext()) {
    const QString cacheDir = caches.next();
    const QString oldKey = QFileInfo(cacheDir).fileName();
    if (liveKeys.contains(oldKey)) {
      continue;
    }
    // 只删空文件夹。非空目录里可能有用户的介绍/图片，绝不递归删除——
    // 之前 removeRecursively 把展示文件连同目录一起删掉，导致画廊黑屏无文本。
    if (QDir(cacheDir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
      if (QDir().rmdir(cacheDir)) {
        actions.append(QStringLiteral("gallery cache empty folder removed: ") + oldKey);
      }
    }
  }
  return actions;
}

/// JSON 字符串转义（只用于 nsc_mod.json 的 name 字段）。
static QString jsonEscape(const QString& s)
{
  QString out;
  for (const QChar c : s) {
    switch (c.unicode()) {
      case '"': out += QStringLiteral("\\\""); break;
      case '\\': out += QStringLiteral("\\\\"); break;
      case '\n': out += QStringLiteral("\\n"); break;
      case '\r': out += QStringLiteral("\\r"); break;
      case '\t': out += QStringLiteral("\\t"); break;
      default:
        if (c.unicode() < 0x20) {
          out += QStringLiteral("\\u%1").arg(c.unicode(), 4, 16, QLatin1Char('0'));
        } else {
          out += c;
        }
        break;
    }
  }
  return out;
}

/// 判断是否只是 MO2 分隔用的空模组（*_separator）或完全空目录。
static bool isSeparatorOrEmptyMod(const QString& modDir)
{
  const QString name = QFileInfo(modDir).fileName();
  if (name.endsWith(QStringLiteral("_separator"), Qt::CaseInsensitive)) {
    return true;
  }
  QDirIterator it(modDir, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot,
                  QDirIterator::Subdirectories);
  return !it.hasNext();
}

int ensureNscModJsonAll(const QString& modsDir)
{
  if (!QFileInfo(modsDir).isDir()) {
    return 0;
  }
  int created = 0;
  const QDir mods(modsDir);
  const QStringList dirs = mods.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QString& dirName : dirs) {
    const QString modDir = mods.absoluteFilePath(dirName);
    if (isSeparatorOrEmptyMod(modDir)) {
      continue;
    }
    const QString metaPath = modDir + QStringLiteral("/nsc_mod.json");
    if (QFileInfo::exists(metaPath)) {
      QFile rf(metaPath);
      if (rf.open(QIODevice::ReadOnly)) {
        const QJsonObject o = QJsonDocument::fromJson(rf.readAll()).object();
        rf.close();
        if (!o.isEmpty() && !o.value(QStringLiteral("kind")).toString().isEmpty()) {
          continue;  // 已有合法描述符，绝不覆盖
        }
      }
    }
    ModInfo info;
    QString displayName = dirName;
    if (readModInfo(modDir, info) && !info.name.isEmpty()) {
      displayName = info.name;
    }
    const QString text =
        QStringLiteral("{\n"
                       "  \"kind\": \"replace\",\n"
                       "  \"name\": \"%1\",\n"
                       "  \"version\": \"\",\n"
                       "  \"needsCpk\": false,\n"
                       "  \"globalOverrides\": false\n"
                       "}\n")
            .arg(jsonEscape(displayName));
    QSaveFile sf(metaPath);
    if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
      sf.write(text.toUtf8());
      if (sf.commit()) {
        ++created;
      }
    }
  }
  return created;
}

}  // namespace nsc
