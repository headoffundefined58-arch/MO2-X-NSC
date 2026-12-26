#include "nsc_roster.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <algorithm>

namespace {

quint32 le32(const QByteArray& b, int off)
{
  if (off < 0 || off + 4 > b.size()) return 0;
  return quint32(uchar(b.at(off))) | (quint32(uchar(b.at(off + 1))) << 8) |
         (quint32(uchar(b.at(off + 2))) << 16) | (quint32(uchar(b.at(off + 3))) << 24);
}

QByteArray stringAt(const QByteArray& b, int pos)
{
  if (pos < 0 || pos >= b.size()) return QByteArray();
  int e = pos;
  while (e < b.size() && b.at(e) != 0) ++e;
  if (e == b.size() || e == pos) return QByteArray();
  return b.mid(pos, e - pos);
}

int locateSof(const QByteArray& b, int* count)
{
  for (int sof = 0x100; sof + 16 <= b.size() && sof < 0x400; sof += 4) {
    const quint32 v = le32(b, sof);
    if (v == 1000 || v == 1001 || v == 1002) {
      const quint32 c = le32(b, sof + 4);
      if (c > 0 && c < 40000) {
        if (count) *count = int(c);
        return sof;
      }
    }
  }
  return -1;
}

/// 记录首字段（+0x00）的相对指针指向 CSP_code。
QByteArray recordCode(const QByteArray& b, int recordAddr)
{
  const quint32 off = le32(b, recordAddr + 0x00);
  if (!off) return QByteArray();
  const qint64 at = qint64(recordAddr) + 0x00 + off;
  if (at < 0 || at >= b.size()) return QByteArray();
  return stringAt(b, int(at));
}

QStringList readSelectParamCodes(const QString& path)
{
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return QStringList();
  const QByteArray b = f.readAll();
  f.close();

  int sof = -1, n = 0;
  for (int s = 0x100; s + 16 <= b.size() && s < 0x400; s += 4) {
    const quint32 v = le32(b, s);
    if (v == 1000 || v == 1001 || v == 1002) {
      const quint32 c = le32(b, s + 4);
      if (c > 0 && c < 40000) { sof = s; n = int(c); break; }
    }
  }
  if (sof < 0) return QStringList();

  QStringList out;
  for (const int recSize : {0x140, 216}) {
    const int ent = sof + 0x10;
    QStringList found;
    for (int i = 0; i < n; ++i) {
      const int e = ent + i * recSize;
      if (e + recSize > b.size()) break;
      const QByteArray code = recordCode(b, e);
      if (code.isEmpty() || code.size() < 4 || code.size() > 8) continue;
      bool ok = true;
      for (char ch : code) {
        const char c = (ch >= 'A' && ch <= 'Z') ? ch - 'A' + 'a' : ch;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'))) { ok = false; break; }
      }
      if (!ok) continue;
      const QString s = QString::fromLatin1(code).toLower();
      if (!found.contains(s)) found.append(s);
    }
    // 合法 CSP_code 至少有一条；否则试另一种记录长度。
    if (!found.isEmpty()) { out = found; break; }
  }
  return out;
}

/// 读 modlist.txt 里 '+' 开头的启用模组名。
/// modlistFile 由 MO2 IOrganizer::profilePath() + "/modlist.txt" 提供（不硬编码）。
QStringList enabledMods(const QString& modlistFile)
{
  QStringList out;
  QFile f(modlistFile);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
  for (const QByteArray& raw : f.readAll().split('\n')) {
    const QByteArray line = raw.trimmed();
    if (line.startsWith('+')) {
      const QString name = QString::fromUtf8(line.mid(1).trimmed());
      if (!name.isEmpty()) out.append(name);
    }
  }
  return out;
}

/// kind=add && needsCpk=true 的 ADD 模组判据（与编译器 addTypeMods 一致）。
bool isAddMod(const QString& modDir)
{
  QFile meta(modDir + QStringLiteral("/nsc_mod.json"));
  if (!meta.open(QIODevice::ReadOnly)) return false;
  const QByteArray j = meta.readAll();
  const QByteArray compact = QByteArray(j).replace(' ', "");
  const bool kindAdd = compact.contains("\"kind\":\"add\"");
  const bool needsCpk = compact.contains("\"needsCpk\":true");
  return kindAdd && needsCpk;
}

/// 按编码探测解码 ini 行（UTF-8 优先，回退 GBK）。
QString decodeLine(const QByteArray& ba)
{
  const QString u = QString::fromUtf8(ba);
  if (!u.contains(QChar(0xFFFD))) return u;
  return QString::fromLocal8Bit(ba);
}

/// 从 ini 文本读某 section 某 key（大小写不敏感），不存在返回空。
QString iniGet(const QList<QByteArray>& lines, const QString& section, const QString& key)
{
  bool in = false;
  for (const QByteArray& raw : lines) {
    const QString line = decodeLine(raw).trimmed();
    if (line.startsWith('[') && line.endsWith(']')) {
      in = line.mid(1, line.size() - 2).trimmed().compare(section, Qt::CaseInsensitive) == 0;
      continue;
    }
    if (!in) continue;
    const int eq = line.indexOf('=');
    if (eq < 0) continue;
    if (line.left(eq).trimmed().compare(key, Qt::CaseInsensitive) == 0)
      return line.mid(eq + 1).trimmed();
  }
  return QString();
}

/// 在 ini 行里设置 section/key=value；保留其它行与段落，必要时追加。
void iniSet(QList<QByteArray>& lines, const QString& section, const QString& key,
            const QString& value)
{
  int secStart = -1, secEnd = -1;  // secEnd = 下一 section 起点或 lines.size()
  for (int i = 0; i < lines.size(); ++i) {
    const QString line = decodeLine(lines.at(i)).trimmed();
    if (line.startsWith('[') && line.endsWith(']')) {
      if (secStart >= 0) {
        if (secEnd < 0) secEnd = i;
      } else if (line.mid(1, line.size() - 2).trimmed().compare(section, Qt::CaseInsensitive) == 0) {
        secStart = i;
      }
    }
  }
  if (secStart >= 0 && secEnd < 0) secEnd = lines.size();

  if (secStart < 0) {
    // 段不存在：追加
    if (!lines.isEmpty() && !lines.last().isEmpty()) lines.append(QByteArray());
    lines.append(('[' + section + ']').toUtf8());
    lines.append((key + '=' + value).toUtf8());
    return;
  }

  // 段内找 key
  for (int i = secStart + 1; i < secEnd; ++i) {
    const QString line = decodeLine(lines.at(i)).trimmed();
    const int eq = line.indexOf('=');
    if (eq >= 0 && line.left(eq).trimmed().compare(key, Qt::CaseInsensitive) == 0) {
      lines[i] = (key + '=' + value).toUtf8();
      return;
    }
  }
  // key 不存在：插到段末
  lines.insert(secEnd, (key + '=' + value).toUtf8());
}

/// 删除 ini 里某个 section（含其所有行）。
void iniRemoveSection(QList<QByteArray>& lines, const QString& section)
{
  int secStart = -1, secEnd = -1;
  for (int i = 0; i < lines.size(); ++i) {
    const QString line = decodeLine(lines.at(i)).trimmed();
    if (line.startsWith('[') && line.endsWith(']')) {
      if (secStart >= 0) {
        if (secEnd < 0) secEnd = i;
      } else if (line.mid(1, line.size() - 2).trimmed().compare(section, Qt::CaseInsensitive) == 0) {
        secStart = i;
      }
    }
  }
  if (secStart < 0) return;
  if (secEnd < 0) secEnd = lines.size();
  for (int i = secEnd - 1; i >= secStart; --i) lines.removeAt(i);
}

/// 列出 ini 里除 [ModManager] 外、含 Page/Slot 键的所有 section 名（= 已分配的 CSP_code）。
QStringList assignedCodes(const QList<QByteArray>& lines)
{
  QStringList out;
  QString cur;
  bool hasAssign = false;
  auto flush = [&]() {
    if (!cur.isEmpty() && cur.compare(QStringLiteral("ModManager"), Qt::CaseInsensitive) != 0 &&
        hasAssign && !out.contains(cur))
      out.append(cur);
  };
  for (const QByteArray& raw : lines) {
    const QString line = decodeLine(raw).trimmed();
    if (line.startsWith('[') && line.endsWith(']')) {
      flush();
      cur = line.mid(1, line.size() - 2).trimmed();
      hasAssign = false;
      continue;
    }
    const int eq = line.indexOf('=');
    if (eq >= 0) {
      const QString k = line.left(eq).trimmed();
      if (k.compare(QStringLiteral("Page"), Qt::CaseInsensitive) == 0 ||
          k.compare(QStringLiteral("Slot"), Qt::CaseInsensitive) == 0 ||
          k.compare(QStringLiteral("Page_NS4"), Qt::CaseInsensitive) == 0 ||
          k.compare(QStringLiteral("Slot_NS4"), Qt::CaseInsensitive) == 0)
        hasAssign = true;
    }
  }
  flush();
  return out;
}

}  // namespace

namespace nsc {
namespace Roster {

bool rosterChangeEnabled(const QString& iniPath)
{
  QFile f(iniPath);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QList<QByteArray> lines = f.readAll().split('\n');
  const QString v = iniGet(lines, QStringLiteral("ModManager"),
                           QStringLiteral("EnableRosterChange"));
  return v.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0 || v == QStringLiteral("1");
}

QString modCharacode(const QString& iniPath)
{
  QFile f(iniPath);
  if (!f.open(QIODevice::ReadOnly)) return QString();
  const QList<QByteArray> lines = f.readAll().split('\n');
  f.close();
  return iniGet(lines, QStringLiteral("ModManager"), QStringLiteral("Characode"));
}

QList<VanillaRow> vanillaRows(const QString& game)
{
  QList<VanillaRow> out;
  const bool ns4 = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;
  const QString res = ns4 ? QStringLiteral(":/nsc/vanilla/NS4.xfbin")
                          : QStringLiteral(":/nsc/vanilla/NSC.xfbin");
  QFile f(res);
  if (!f.open(QIODevice::ReadOnly)) return out;
  const QByteArray b = f.readAll();
  f.close();

  int sof = -1, n = 0;
  for (int s = 0x100; s + 16 <= b.size() && s < 0x400; s += 4) {
    const quint32 v = le32(b, s);
    if (v == 1000 || v == 1001 || v == 1002) {
      const quint32 c = le32(b, s + 4);
      if (c > 0 && c < 40000) { sof = s; n = int(c); break; }
    }
  }
  if (sof < 0) return out;

  // NSC 记录 0x140B；NS4 记录 216B，首字段都是指向 CSP_code 的相对指针。
  const int recSize = ns4 ? 216 : 0x140;
  const int ent = sof + 0x10;
  for (int i = 0; i < n; ++i) {
    const int e = ent + i * recSize;
    if (e + recSize > b.size()) break;
    const QByteArray code = recordCode(b, e);
    if (code.isEmpty()) continue;
    VanillaRow row;
    row.code = code;
    row.page = int(le32(b, e + 0x08));
    row.slot = int(le32(b, e + 0x0C));
    row.costume = int(le32(b, e + 0x10));
    out.append(row);
  }
  return out;
}

QMap<QByteArray, Assign> readAssignments(const QString& modDir, const QString& game)
{
  QMap<QByteArray, Assign> out;
  const bool ns4 = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;
  for (const QString& ini : configDirsOf(modDir)) {
    QFile f(ini);
    if (!f.open(QIODevice::ReadOnly)) continue;
    const QList<QByteArray> lines = f.readAll().split('\n');
    if (!rosterChangeEnabled(ini)) continue;
    for (const QString& code : assignedCodes(lines)) {
      // 按游戏选主字段，缺则回退到另一组。
      QString p = iniGet(lines, code, ns4 ? QStringLiteral("Page_NS4") : QStringLiteral("Page"));
      QString s = iniGet(lines, code, ns4 ? QStringLiteral("Slot_NS4") : QStringLiteral("Slot"));
      if (p.isEmpty()) p = iniGet(lines, code, QStringLiteral("Page"));
      if (s.isEmpty()) s = iniGet(lines, code, QStringLiteral("Slot"));
      Assign a;
      a.page = p.isEmpty() ? -1 : p.toInt();
      a.slot = s.isEmpty() ? -1 : s.toInt();
      const QString c = iniGet(lines, code, QStringLiteral("Costume"));
      a.costume = c.isEmpty() ? -1 : c.toInt();
      out.insert(code.toUtf8().toLower(), a);
    }
  }
  return out;
}

bool writeAssignments(const QString& iniPath,
                      const QList<QPair<QByteArray, Assign>>& items,
                      const QString& game, QString* err)
{
  QFile f(iniPath);
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = QStringLiteral("cannot open ini: ") + iniPath;
    return false;
  }
  QList<QByteArray> lines = f.readAll().split('\n');
  f.close();

  // 启用显式分配
  iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("EnableRosterChange"),
         QStringLiteral("true"));
  const bool ns4 = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;

  for (const auto& item : items) {
    const QString code = QString::fromUtf8(item.first);
    if (code.isEmpty()) continue;
    const Assign& a = item.second;
    // 主字段 + 镜像字段都写，保证 NSC/NS4 两套工具链都能读。
    const QString pv = QString::number(qMax(0, a.page));
    const QString sv = QString::number(qMax(0, a.slot));
    const QString cv = QString::number(qMax(0, a.costume));
    iniSet(lines, code, QStringLiteral("Page"), pv);
    iniSet(lines, code, QStringLiteral("Slot"), sv);
    iniSet(lines, code, QStringLiteral("Page_NS4"), pv);
    iniSet(lines, code, QStringLiteral("Slot_NS4"), sv);
    iniSet(lines, code, QStringLiteral("Costume"), cv);
  }

  QFile out(iniPath);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (err) *err = QStringLiteral("cannot write ini: ") + iniPath;
    return false;
  }
  out.write(lines.join('\n'));
  out.close();
  Q_UNUSED(ns4);
  return true;
}

bool writeCostumeAssignment(const QString& iniPath, const Assign& a, QString* err)
{
  QFile f(iniPath);
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = QStringLiteral("cannot open ini: ") + iniPath;
    return false;
  }
  QList<QByteArray> lines = f.readAll().split('\n');
  f.close();

  iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("EnableRosterChange"),
         QStringLiteral("true"));
  iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("Page"),
         QString::number(qMax(0, a.page)));
  iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("Slot"),
         QString::number(qMax(0, a.slot)));
  iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("Costume"),
         QString::number(qMax(0, a.costume)));

  QFile out(iniPath);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (err) *err = QStringLiteral("cannot write ini: ") + iniPath;
    return false;
  }
  out.write(lines.join('\n'));
  out.close();
  return true;
}

bool clearAssignments(const QString& iniPath, QString* err)
{
  QFile f(iniPath);
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = QStringLiteral("cannot open ini: ") + iniPath;
    return false;
  }
  QList<QByteArray> lines = f.readAll().split('\n');
  f.close();
  iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("EnableRosterChange"),
         QStringLiteral("false"));
  for (const QString& code : assignedCodes(lines)) iniRemoveSection(lines, code);
  QFile out(iniPath);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (err) *err = QStringLiteral("cannot write ini: ") + iniPath;
    return false;
  }
  out.write(lines.join('\n'));
  return true;
}

QStringList configDirsOf(const QString& modDir)
{
  QStringList out;
  QDirIterator it(modDir,
                  QStringList{QStringLiteral("character_config.ini"),
                              QStringLiteral("model_config.ini")},
                  QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString ini = it.next();
    const QString d = QFileInfo(ini).absolutePath();
    if (!out.contains(d)) out.append(d);
  }
  out.sort();
  return out;
}

bool explicitSlotForFrag(const QString& frag, int& page, int& slot)
{
  page = -1;
  slot = -1;
  // frag = <cfgDir>/data 或 <cfgDir>/data.nsc_shadowed... → cfgDir = 父目录
  QDir d(frag);
  if (d.dirName().compare(QStringLiteral("data"), Qt::CaseInsensitive) == 0 ||
      d.dirName().startsWith(QStringLiteral("data.nsc_shadowed"), Qt::CaseInsensitive))
    d.cdUp();
  const QString cfgDir = d.absolutePath();

  QString iniPath;
  for (const QString& f : QStringList{QStringLiteral("character_config.ini"),
                                      QStringLiteral("model_config.ini")}) {
    const QString p = cfgDir + QLatin1Char('/') + f;
    if (QFileInfo::exists(p)) { iniPath = p; break; }
  }
  if (iniPath.isEmpty() || !rosterChangeEnabled(iniPath)) return false;

  QFile f(iniPath);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QList<QByteArray> lines = f.readAll().split('\n');
  f.close();
  // 取第一个带 Page/Slot 的 [code] 段（该角色 costume 0）
  for (const QString& code : assignedCodes(lines)) {
    QString pv = iniGet(lines, code, QStringLiteral("Page"));
    QString sv = iniGet(lines, code, QStringLiteral("Slot"));
    if (pv.isEmpty()) pv = iniGet(lines, code, QStringLiteral("Page_NS4"));
    if (sv.isEmpty()) sv = iniGet(lines, code, QStringLiteral("Slot_NS4"));
    if (pv.isEmpty() || sv.isEmpty()) continue;
    bool pok = false, sok = false;
    const int p = pv.toInt(&pok), s = sv.toInt(&sok);
    if (pok && sok && p >= 0 && s > 0) {
      page = p;
      slot = s;
      return true;
    }
  }
  return false;
}

QList<Entry> listAddEntries(const QString& modsPath, const QString& modlistFile,
                            const QString& game)
{
  QList<Entry> out;
  for (const QString& name : enabledMods(modlistFile)) {
    const QString modDir = modsPath + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir() || !isAddMod(modDir)) continue;

    for (const QString& cfgDir : configDirsOf(modDir)) {
      // 找该 cfgDir 下的 ini（显式分配写回目标）。必须先找 ini：
      // 编译后的 ADD 模组没有 CSP 碎片，只有 ini 能读出 code。
      QString iniPath;
      for (const QString& f : QStringList{QStringLiteral("character_config.ini"),
                                          QStringLiteral("model_config.ini")}) {
        const QString p = cfgDir + QLatin1Char('/') + f;
        if (QFileInfo::exists(p)) { iniPath = p; break; }
      }
      if (iniPath.isEmpty()) continue;

      // CSP 碎片：<cfgDir>/data/ui/max/select/characterSelectParam.xfbin
      QString csp = cfgDir + QStringLiteral("/data/ui/max/select/characterSelectParam.xfbin");
      if (!QFileInfo::exists(csp)) {
        // 兼容 data.nsc_shadowed 命名
        QDirIterator it(cfgDir, QStringList{QStringLiteral("characterSelectParam.xfbin")},
                        QDir::Files, QDirIterator::Subdirectories);
        csp = it.hasNext() ? it.next() : QString();
      }
      const bool noFrag = csp.isEmpty();

      // 头像：画廊会把 mod_config.ini / mod_icon.png 移入
      // plugins/nsc_gallery_cache/<模组根名>/。cacheKey 用的是模组根名，
      // 不是当前 cfgDir（如 3ssk_01）；从 enabledMods 的 name 直接取。
      QString modIcon;
      {
        // ADD 忍者头像统一优先读画廊 cache：plugins/nsc_gallery_cache/<模组根名>/。
        // 文件名不限 mod_icon.png，与画廊 coverInCache 一致（任意 png/jpg/jpeg，
        // 优先 mod_icon/thumbnail），这样 ADD 忍者只要 cache 有展示图就能显示。
        QString key = name;  // 模组根目录名，与画廊 cacheKey 一致
        for (const QChar c : {QChar('/'), QChar('\\'), QChar(':'), QChar('*'),
                              QChar('?'), QChar('"'), QChar('<'), QChar('>'),
                              QChar('|')}) {
          key.replace(c, QLatin1Char('_'));
        }
        key = key.trimmed();
        if (key.isEmpty()) key = QStringLiteral("mod");
        const QString cacheDir = QCoreApplication::applicationDirPath() +
            QStringLiteral("/plugins/nsc_gallery_cache/") + key;
        QDir cd(cacheDir);
        const QStringList imgs = cd.entryList(
            QStringList{QStringLiteral("*.png"), QStringLiteral("*.jpg"),
                        QStringLiteral("*.jpeg")},
            QDir::Files | QDir::Readable, QDir::Name);
        const QStringList preferred{
            QStringLiteral("mod_icon.png"), QStringLiteral("mod_icon.jpg"),
            QStringLiteral("mod_icon.jpeg"), QStringLiteral("thumbnail.png"),
            QStringLiteral("thumbnail.jpg"), QStringLiteral("thumbnail.jpeg")};
        for (const QString& want : preferred) {
          for (const QString& f : imgs) {
            if (f.compare(want, Qt::CaseInsensitive) == 0) {
              modIcon = cd.absoluteFilePath(f);
              break;
            }
          }
          if (!modIcon.isEmpty()) break;
        }
        if (modIcon.isEmpty() && !imgs.isEmpty())
          modIcon = cd.absoluteFilePath(imgs.first());

        // cache 无展示图时，回退到模组目录/子目录的 mod_icon.png（源目录）。
        if (modIcon.isEmpty()) {
          QDir dir = QFileInfo(iniPath).absoluteDir();
          for (int up = 0; up < 6 && modIcon.isEmpty(); ++up) {
            const QString cand = dir.absoluteFilePath(QStringLiteral("mod_icon.png"));
            if (QFileInfo::exists(cand)) { modIcon = cand; break; }
            if (!dir.cdUp()) break;
          }
        }
      }

      const auto assigns = readAssignments(modDir, game);

      // 编译后 CSP 碎片被移走时，回退：从 character_config.ini 的 [code] 段读 code。
      // 每个 [code] 段的 Page/Slot/Costume 就是它的分配；显式分配仍由 assigns 覆盖。
      if (noFrag) {
        QFile f(iniPath);
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QList<QByteArray> lines = f.readAll().split('\n');
        f.close();
        for (const QString& code : assignedCodes(lines)) {
          const QByteArray key = code.toUtf8();
          Entry row;
          row.code = key;
          row.modDir = modDir;
          row.iniPath = iniPath;
          row.modIcon = modIcon;
          const bool ns4 = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;
          const QString suffix = ns4 ? QStringLiteral("_NS4") : QString();
          QString pv = iniGet(lines, code, QStringLiteral("Page") + suffix);
          QString sv = iniGet(lines, code, QStringLiteral("Slot") + suffix);
          QString cv = iniGet(lines, code, QStringLiteral("Costume"));
          bool pok = false, sok = false, cok = false;
          row.page = pv.isEmpty() ? -1 : pv.toInt(&pok);
          row.slot = sv.isEmpty() ? -1 : sv.toInt(&sok);
          row.costume = cv.isEmpty() ? 0 : cv.toInt(&cok);
          if (!pok) row.page = -1;
          if (!sok) row.slot = -1;
          if (!cok) row.costume = 0;
          const auto it2 = assigns.constFind(key.toLower());
          if (it2 != assigns.constEnd()) {
            if (it2->page >= 0) row.page = it2->page;
            if (it2->slot >= 0) row.slot = it2->slot;
            if (it2->costume >= 0) row.costume = it2->costume;
          }
          out.append(row);
        }
        continue;
      }

      QFile file(csp);
      if (!file.open(QIODevice::ReadOnly)) continue;
      const QByteArray b = file.readAll();
      file.close();
      int n = 0;
      const int sof = locateSof(b, &n);
      if (sof < 0 || n <= 0) continue;
      const int ent = sof + 0x10;
      constexpr int REC = 0x140, PAGE_OFF = 0x08, SLOT_OFF = 0x0C, COSTUME_OFF = 0x10;

      for (int i = 0; i < n; ++i) {
        const int e = ent + i * REC;
        if (e + REC > b.size()) break;
        const QByteArray code = recordCode(b, e);
        if (code.isEmpty()) continue;
        Entry row;
        row.code = code;
        row.modDir = modDir;
        row.iniPath = iniPath;
        row.modIcon = modIcon;
        row.page = int(le32(b, e + PAGE_OFF));
        row.slot = int(le32(b, e + SLOT_OFF));
        row.costume = int(le32(b, e + COSTUME_OFF));
        // 显式分配覆盖（编辑器写回的值优先于碎片原始值）
        const auto it2 = assigns.constFind(code.toLower());
        if (it2 != assigns.constEnd()) {
          if (it2->page >= 0) row.page = it2->page;
          if (it2->slot >= 0) row.slot = it2->slot;
          if (it2->costume >= 0) row.costume = it2->costume;
        }
        out.append(row);
      }
    }
  }
  return out;
}

/// nsc-toolchain 的根不是 MO2 实例目录（basePath），而是它的父目录：
///   basePath = E:/MO2（2.5.2）/NARUTO X BORUTO
///   toolchain = E:/MO2（2.5.2）/nsc-toolchain
/// 旧实现把 /nsc-toolchain 拼在 basePath 下，导致「还原点」找不到 vanilla 表。
/// 正确做法：只从 basePath 的父目录取，不再兼容实例目录下的错误路径。
static QString toolchainRoot(const QString& basePath)
{
  // basePath 是 MO2 实例目录（.../MO2（2.5.2）/NARUTO X BORUTO），
  // nsc-toolchain 固定在其父级（.../MO2（2.5.2）/nsc-toolchain）。
  // 不再兼容实例目录下的错误路径；cdUp 失败返回空串，让读表报错而不是拼错路径。
  QDir inst(basePath);
  if (!inst.cdUp()) return QString();
  return inst.absoluteFilePath(QStringLiteral("nsc-toolchain"));
}

static QString baseTablePath(const QString& basePath, const QString& game)
{
  const QString g = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0
                        ? QStringLiteral("NS4") : QStringLiteral("NSC");
  return toolchainRoot(basePath) + QStringLiteral("/ParamFiles/") + g +
         QStringLiteral("/characterSelectParam.xfbin");
}

static QString vanillaTablePath(const QString& basePath, const QString& game)
{
  const QString g = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0
                        ? QStringLiteral("NS4") : QStringLiteral("NSC");
  return toolchainRoot(basePath) + QStringLiteral("/ParamFiles/") + g +
         QStringLiteral("/characterSelectParam_vanilla.xfbin");
}

QList<VanillaRow> readBaseTable(const QString& basePath, const QString& game, QString* err)
{
  QList<VanillaRow> out;
  const QString path = baseTablePath(basePath, game);
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = QStringLiteral("cannot open base table: ") + path;
    return out;
  }
  const QByteArray b = f.readAll();
  f.close();
  int n = 0;
  const int sof = locateSof(b, &n);
  if (sof < 0) {
    if (err) *err = QStringLiteral("bad base table: ") + path;
    return out;
  }
  const bool ns4 = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;
  const int rec = ns4 ? 216 : 0x140;
  const int ent = sof + 0x10;
  for (int i = 0; i < n; ++i) {
    const int e = ent + i * rec;
    if (e + rec > b.size()) break;
    const QByteArray code = recordCode(b, e);
    if (code.isEmpty()) continue;
    VanillaRow row;
    row.code = code;
    row.page = int(le32(b, e + 0x08));
    row.slot = int(le32(b, e + 0x0C));
    row.costume = int(le32(b, e + 0x10));
    out.append(row);
  }
  return out;
}

bool writeBaseTable(const QString& basePath, const QString& game,
                    const QList<VanillaRow>& rows, QString* err)
{
  const QString path = baseTablePath(basePath, game);
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = QStringLiteral("cannot open base table: ") + path;
    return false;
  }
  QByteArray b = f.readAll();
  f.close();
  int n = 0;
  const int sof = locateSof(b, &n);
  if (sof < 0) {
    if (err) *err = QStringLiteral("bad base table: ") + path;
    return false;
  }
  const bool ns4 = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;
  const int rec = ns4 ? 216 : 0x140;
  const int ent = sof + 0x10;

  // 同名 code 按出现顺序依次消费，等价于官方整表 SaveFileAs。
  QHash<QByteArray, QList<int>> targets;
  for (int i = 0; i < rows.size(); ++i) targets[rows.at(i).code].append(i);
  QHash<QByteArray, int> consumed;
  for (int i = 0; i < n; ++i) {
    const int e = ent + i * rec;
    if (e + rec > b.size()) break;
    const QByteArray code = recordCode(b, e);
    if (code.isEmpty()) continue;
    const auto it = targets.constFind(code);
    if (it == targets.constEnd()) continue;
    const int idx = consumed.value(code, 0);
    if (idx >= it.value().size()) continue;
    consumed.insert(code, idx + 1);
    const VanillaRow& r = rows.at(it.value().at(idx));
    for (int off = 0; off < 3; ++off) {
      const qint32 v = off == 0 ? r.page : (off == 1 ? r.slot : r.costume);
      const int at = e + 0x08 + off * 4;
      b[at]     = char(uchar(quint32(v) & 0xff));
      b[at + 1] = char(uchar((quint32(v) >> 8) & 0xff));
      b[at + 2] = char(uchar((quint32(v) >> 16) & 0xff));
      b[at + 3] = char(uchar((quint32(v) >> 24) & 0xff));
    }
  }
  QFile out(path);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (err) *err = QStringLiteral("cannot write base table: ") + path;
    return false;
  }
  out.write(b);
  out.close();
  return true;
}

bool restoreBaseTable(const QString& basePath, const QString& game, QString* err)
{
  const QString dst = baseTablePath(basePath, game);
  const QString src = vanillaTablePath(basePath, game);
  if (!QFileInfo::exists(src)) {
    if (err) *err = QStringLiteral("vanilla base table missing: ") + src;
    return false;
  }
  if (QFile::exists(dst) && !QFile::remove(dst)) {
    if (err) *err = QStringLiteral("cannot remove base table: ") + dst;
    return false;
  }
  if (!QFile::copy(src, dst)) {
    if (err) *err = QStringLiteral("cannot restore base table: ") + dst;
    return false;
  }
  return true;
}

int restoreInitialTable(const QString& basePath, const QString& modsPath,
                        const QString& modlistFile, const QString& game,
                        QStringList* errs)
{
  int count = 0;

  for (const QString& name : enabledMods(modlistFile)) {
    const QString modDir = modsPath + QLatin1Char('/') + name;
    if (!QFileInfo(modDir).isDir() || !isAddMod(modDir)) continue;

    for (const QString& cfgDir : configDirsOf(modDir)) {
      // CSP 碎片：模组作者打包时的原始 Page/Slot/Costume（未被编辑器写脏）。
      const QString csp = cfgDir + QStringLiteral("/data/ui/max/select/characterSelectParam.xfbin");
      QString cspPath = csp;
      if (!QFileInfo::exists(cspPath)) {
        QDirIterator it(cfgDir, QStringList{QStringLiteral("characterSelectParam.xfbin")},
                        QDir::Files, QDirIterator::Subdirectories);
        cspPath = it.hasNext() ? it.next() : QString();
      }
      if (cspPath.isEmpty()) continue;

      QFile cf(cspPath);
      if (!cf.open(QIODevice::ReadOnly)) continue;
      const QByteArray b = cf.readAll();
      cf.close();
      int n = 0;
      const int sof = locateSof(b, &n);
      if (sof < 0 || n <= 0) continue;
      const int ent = sof + 0x10;
      constexpr int REC = 0x140;

      // 注册 ini（写回目标）。
      QString iniPath;
      for (const QString& f : QStringList{QStringLiteral("character_config.ini"),
                                          QStringLiteral("model_config.ini")}) {
        const QString p = cfgDir + QLatin1Char('/') + f;
        if (QFileInfo::exists(p)) { iniPath = p; break; }
      }
      if (iniPath.isEmpty()) continue;

      QFile inf(iniPath);
      if (!inf.open(QIODevice::ReadOnly)) {
        if (errs) errs->append(QStringLiteral("cannot open ini: ") + iniPath);
        continue;
      }
      QList<QByteArray> lines = inf.readAll().split('\n');
      inf.close();
      iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("EnableRosterChange"),
             QStringLiteral("true"));

      bool wrote = false;
      const bool isCostumeMod = !modCharacode(iniPath).isEmpty();
      for (int i = 0; i < n; ++i) {
        const int e = ent + i * REC;
        if (e + REC > b.size()) break;
        const QByteArray code = recordCode(b, e);
        if (code.isEmpty()) continue;
        const int pg = int(qint32(le32(b, e + 0x08)));
        const int sl = int(qint32(le32(b, e + 0x0C)));
        const int cs = int(qint32(le32(b, e + 0x10)));
        const QString pv = QString::number(qMax(0, pg));
        const QString sv = QString::number(qMax(0, sl));
        const QString cv = QString::number(qMax(0, cs));

        if (isCostumeMod) {
          // ADD 时装：作者预设写在 [ModManager] 段（Characode=原版角色）。
          iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("Page"), pv);
          iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("Slot"), sv);
          iniSet(lines, QStringLiteral("ModManager"), QStringLiteral("Costume"), cv);
        }
        // 两套字段都写，NSC/NS4 工具链都能读。
        iniSet(lines, QString::fromUtf8(code), QStringLiteral("Page"), pv);
        iniSet(lines, QString::fromUtf8(code), QStringLiteral("Slot"), sv);
        iniSet(lines, QString::fromUtf8(code), QStringLiteral("Page_NS4"), pv);
        iniSet(lines, QString::fromUtf8(code), QStringLiteral("Slot_NS4"), sv);
        iniSet(lines, QString::fromUtf8(code), QStringLiteral("Costume"), cv);
        wrote = true;
      }

      if (wrote) {
        QFile out(iniPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
          if (errs) errs->append(QStringLiteral("cannot write ini: ") + iniPath);
          continue;
        }
        out.write(lines.join('\n'));
        out.close();
        ++count;
      }
    }
  }

  QString err;
  if (!restoreBaseTable(basePath, game, &err) && errs) errs->append(err);
  return count;
}

QSet<QPair<int, int>> vanillaOccupiedSlots(const QString& basePath, const QString& game)
{
  Q_UNUSED(basePath);
  QSet<QPair<int, int>> out;
  const bool ns4 = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0;
  // 直接用内嵌完整原版表：NSC 含工具链表缺的 9nns00(P7/S12)。
  // NSC 只把 costume0 算占格；NS4 多套服装共用一格，所有行都算占格。
  for (const auto& row : vanillaRows(game)) {
    if (row.page < 0 || row.slot <= 0) continue;
    if (ns4 || row.costume == 0) out.insert(qMakePair(row.page, row.slot));
  }
  return out;
}

bool findFreeSlot(const QSet<QPair<int, int>>& occupied,
                  const QSet<QPair<int, int>>& used,
                  int pages, int lastSlot, int& page, int& slot)
{
  for (int p = 0; p < pages; ++p) {
    for (int s = 1; s <= lastSlot; ++s) {
      const QPair<int, int> k(p, s);
      if (!occupied.contains(k) && !used.contains(k)) {
        page = p;
        slot = s;
        return true;
      }
    }
  }
  return false;
}

}  // namespace Roster
}  // namespace nsc
