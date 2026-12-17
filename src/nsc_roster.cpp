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
      // CSP 碎片：<cfgDir>/data/ui/max/select/characterSelectParam.xfbin
      QString csp = cfgDir + QStringLiteral("/data/ui/max/select/characterSelectParam.xfbin");
      if (!QFileInfo::exists(csp)) {
        // 兼容 data.nsc_shadowed 命名
        QDirIterator it(cfgDir, QStringList{QStringLiteral("characterSelectParam.xfbin")},
                        QDir::Files, QDirIterator::Subdirectories);
        csp = it.hasNext() ? it.next() : QString();
      }
      if (csp.isEmpty()) continue;

      // 找该 cfgDir 下的 ini（显式分配写回目标）
      QString iniPath;
      for (const QString& f : QStringList{QStringLiteral("character_config.ini"),
                                          QStringLiteral("model_config.ini")}) {
        const QString p = cfgDir + QLatin1Char('/') + f;
        if (QFileInfo::exists(p)) { iniPath = p; break; }
      }
      if (iniPath.isEmpty()) continue;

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

      QFile file(csp);
      if (!file.open(QIODevice::ReadOnly)) continue;
      const QByteArray b = file.readAll();
      file.close();
      int n = 0;
      const int sof = locateSof(b, &n);
      if (sof < 0 || n <= 0) continue;
      const int ent = sof + 0x10;
      constexpr int REC = 0x140, PAGE_OFF = 0x08, SLOT_OFF = 0x0C, COSTUME_OFF = 0x10;

      const auto assigns = readAssignments(modDir, game);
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

// ============================================================================
// 招式绑时装：PSP 表读写与模组生成
// ============================================================================

/// 记录里某个相对指针字段指向的短字符串。
/// XFBIN 约定：字符串地址 = 记录地址 + 字段偏移 + 该字段的 32 位值。
static QByteArray pspString(const QByteArray& b, int recordAddr, int fieldOff)
{
  const quint32 rel = le32(b, recordAddr + fieldOff);
  if (!rel) return QByteArray();
  const qint64 at = qint64(recordAddr) + fieldOff + rel;
  if (at < 0 || at >= b.size()) return QByteArray();
  return stringAt(b, int(at));
}

QList<PspEntry> readPspTable(const QString& path, QString* err)
{
  QList<PspEntry> out;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    if (err) *err = QStringLiteral("无法打开 PSP 表: ") + path;
    return out;
  }
  const QByteArray b = f.readAll();
  f.close();
  int n = 0;
  const int sof = locateSof(b, &n);
  if (sof < 0 || n <= 0) {
    if (err) *err = QStringLiteral("PSP 表 SOF 无效: ") + path;
    return out;
  }
  const int ent = sof + 0x10;
  constexpr int REC = 0x40;
  for (int i = 0; i < n; ++i) {
    const int o = ent + i * REC;
    if (o + REC > b.size()) break;
    PspEntry e;
    e.recordOffset = o;
    e.pspId = int(qint32(le32(b, o + 0x00)));
    e.characodeId = int(qint32(le32(b, o + 0x04)));
    // CostumeID 在官方模型里存在；项目验证的偏移集合未含它，
    // 这里用 nsc_cpk.cpp 同款策略：先按 +0x08 读（多数版本），
    // 该字段在部分表是小端 int，直接取。
    e.costumeId = int(qint32(le32(b, o + 0x08)));
    e.mainPspId = int(qint32(le32(b, o + 0x34)));
    e.refCharacodeId = int(qint32(le32(b, o + 0x38)));
    e.code = pspString(b, o, 0x10);
    e.jutsu1 = pspString(b, o, 0x20);
    e.jutsu2 = pspString(b, o, 0x28);
    if (e.code.isEmpty() && e.pspId < 0) continue;
    out.append(e);
  }
  return out;
}

/// 解析 characode.bin.xfbin：返回 [(index, code)]。
/// characode 表是 NUCC 内联 4 字节码表（非标准 SOF 记录）。
/// 数据段里连续排列形如 [0-9][a-z][a-z][a-z] 的 4 字节码，出现顺序即 CharacodeID。
/// （实测 2.1.2.1 表：186 个 code，从 2nrt=0 开始。）
static QList<QPair<int, QByteArray>> readCharacodeCodes(const QString& path)
{
  QList<QPair<int, QByteArray>> out;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return out;
  const QByteArray b = f.readAll();
  f.close();
  for (int i = 0; i + 4 <= b.size(); ++i) {
    const char c0 = b.at(i), c1 = b.at(i + 1), c2 = b.at(i + 2), c3 = b.at(i + 3);
    if (c0 >= '0' && c0 <= '9' && c1 >= 'a' && c1 <= 'z' &&
        c2 >= 'a' && c2 <= 'z' && c3 >= 'a' && c3 <= 'z') {
      // 前一字节不是字母/数字（避免命中长串中间），后一字节是 0 或非小写字母。
      const bool prevOk = (i == 0) || !(b.at(i - 1) >= 'a' && b.at(i - 1) <= 'z');
      const bool nextOk = (i + 4 >= b.size()) ||
                          !(b.at(i + 4) >= 'a' && b.at(i + 4) <= 'z');
      if (prevOk && nextOk) {
        out.append(qMakePair(out.size(), QByteArray(b.constData() + i, 4)));
        i += 3;  // 跳过已消费的 4 字节
      }
    }
  }
  return out;
}

/// 从 message 表读 char_XXXX 对应的显示名（UTF-16LE 或 UTF-8）。
static QByteArray readMessageName(const QString& path, const QByteArray& msgId)
{
  if (msgId.isEmpty()) return QByteArray();
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return QByteArray();
  const QByteArray b = f.readAll();
  f.close();
  // messageInfo 里 id 与文本相邻：先找 id（ASCII），再取后续可读 UTF-16LE 串。
  const QByteArray needle = msgId;
  const int at = b.indexOf(needle);
  if (at < 0) return QByteArray();
  // UTF-16LE 文本在 id 之后；扫描连续的双字节可打印区。
  const int start = at + needle.size() + 2;
  QByteArray name;
  for (int p = start; p + 1 < b.size() && p < start + 200; p += 2) {
    const ushort ch = quint16(uchar(b.at(p))) | (quint16(uchar(b.at(p + 1))) << 8);
    if (ch == 0) break;
    if (ch >= 0x4e00 && ch <= 0x9fff) {  // CJK
      name.append(QString::fromUtf16(&ch, 1).toUtf8());
    } else if (ch >= 0x20 && ch < 0x7f) {
      name.append(char(ch));
    } else if (name.isEmpty()) {
      continue;
    } else {
      break;
    }
  }
  return name;
}

QList<CostumeTarget> listCostumeTargets(const QString& basePath, const QString& game,
                                        QString* err)
{
  QList<CostumeTarget> out;
  const QString g = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0
                        ? QStringLiteral("NS4") : QStringLiteral("NSC");
  const QString root = toolchainRoot(basePath) + QStringLiteral("/ParamFiles/") + g;
  const QString pspPath = root + QStringLiteral("/playerSettingParam.bin.xfbin");
  const QString msgPath = root + QStringLiteral("/message/WIN64/zhcn/messageInfo.bin.xfbin");

  // PSP code 形如 "3kks00"/"3kks07"：前 4 字节 = 角色 code，末 2 位 = 时装序号。
  // CharacodeID 直接读 PSP 记录 +0x04（实测 3kks=91、2kks=18），可靠。
  const QList<PspEntry> psps = readPspTable(pspPath, err);
  if (psps.isEmpty()) return out;

  QSet<QByteArray> seen;  // "code|costume" 去重
  for (const PspEntry& e : psps) {
    if (e.code.size() < 6 || e.characodeId < 0) continue;
    const QByteArray role = e.code.left(4);
    // 末两位必须是数字（时装序号）
    const QByteArray suffix = e.code.right(2);
    bool ok = false;
    const int costume = suffix.toInt(&ok);
    if (!ok) continue;
    // 角色 code 必须形如 [0-9][a-z][a-z][a-z]
    if (!(role.at(0) >= '0' && role.at(0) <= '9' &&
          role.at(1) >= 'a' && role.at(1) <= 'z')) continue;
    const QByteArray key = role + '|' + QByteArray::number(costume);
    if (seen.contains(key)) continue;
    seen.insert(key);

    CostumeTarget t;
    t.characode = role;
    t.characodeId = e.characodeId;
    t.costumeId = costume;
    // 角色名：优先用本角色 cost=0 那条 PSP 的名字 message id。
    t.name = readMessageName(msgPath, e.jutsu1);
    out.append(t);
  }
  // 按角色 code、时装序号排序，便于 UI 阅读
  std::sort(out.begin(), out.end(), [](const CostumeTarget& a, const CostumeTarget& b) {
    if (a.characode != b.characode) return a.characode < b.characode;
    return a.costumeId < b.costumeId;
  });
  return out;
}

BindResult bindMovesetToCostume(const QString& modsPath, const QString& modlistFile,
                                const QString& sourceModDir,
                                const QString& sourceCharacode,
                                const CostumeTarget& target,
                                const QString& game)
{
  BindResult r;
  Q_UNUSED(sourceCharacode);
  const QString g = game.compare(QStringLiteral("NS4"), Qt::CaseInsensitive) == 0
                        ? QStringLiteral("NS4") : QStringLiteral("NSC");

  // 1) 找源招式包的 PSP 碎片（递归）
  QString srcPsp;
  QDirIterator it(sourceModDir,
                  QStringList{QStringLiteral("playerSettingParam.bin.xfbin")},
                  QDir::Files, QDirIterator::Subdirectories);
  if (it.hasNext()) srcPsp = it.next();
  if (srcPsp.isEmpty()) {
    r.errors.append(QStringLiteral("源模组无 playerSettingParam.bin.xfbin"));
    return r;
  }
  const QList<PspEntry> srcPsps = readPspTable(srcPsp);
  if (srcPsps.isEmpty()) {
    r.errors.append(QStringLiteral("源 PSP 表无有效条目"));
    return r;
  }

  // 2) 生成目标 PSP 碎片：复制源文件字节，把每条记录的 CharacodeID 改成目标
  //    原版角色，CostumeID 改成目标时装槽，消除占槽。
  QFile sf(srcPsp);
  if (!sf.open(QIODevice::ReadOnly)) {
    r.errors.append(QStringLiteral("无法读取源 PSP 碎片"));
    return r;
  }
  QByteArray pspData = sf.readAll();
  sf.close();
  int n = 0;
  const int sof = locateSof(pspData, &n);
  if (sof < 0) {
    r.errors.append(QStringLiteral("源 PSP SOF 无效"));
    return r;
  }
  const int ent = sof + 0x10;
  constexpr int REC = 0x40;
  auto putI32 = [&pspData](int off, qint32 v) {
    if (off < 0 || off + 4 > pspData.size()) return;
    pspData[off] = char(uchar(quint32(v)));
    pspData[off + 1] = char(uchar(quint32(v) >> 8));
    pspData[off + 2] = char(uchar(quint32(v) >> 16));
    pspData[off + 3] = char(uchar(quint32(v) >> 24));
  };
  for (int i = 0; i < n; ++i) {
    const int o = ent + i * REC;
    if (o + REC > pspData.size()) break;
    putI32(o + 0x04, target.characodeId);  // CharacodeID -> 原版宿主
    putI32(o + 0x38, target.characodeId);  // ReferenceCharacodeID 同步
    // 时装槽：官方 PSP 的 +0x08 存 CostumeID（本项目 nsc_cpk 未改它，
    // 这里按目标槽写；若该表用别的偏移，编译链会再规范化）。
    putI32(o + 0x08, target.costumeId);
    // MainPSP=-1 保持独立招式集（切到该时装用这套招式）。
  }

  // 3) 组装目标模组目录：Models/<host>_moveset/ 下放 data/spc/PSP + 注册 ini
  const QString modName = QStringLiteral("CRE_%1_%2_C%3")
      .arg(QString::fromUtf8(target.characode))
      .arg(QStringLiteral("moveset"))
      .arg(target.costumeId);
  const QString modDir = modsPath + QLatin1Char('/') + modName;
  if (QFileInfo::exists(modDir)) {
    r.errors.append(QStringLiteral("目标模组目录已存在: ") + modName);
    return r;
  }
  const QString cfgDir = modDir + QStringLiteral("/Models/") +
      QString::fromUtf8(target.characode) + QStringLiteral("_mv");
  const QString spcDir = cfgDir + QStringLiteral("/data/spc");
  if (!QDir().mkpath(spcDir)) {
    r.errors.append(QStringLiteral("无法创建目录: ") + spcDir);
    return r;
  }
  { QFile o(spcDir + QStringLiteral("/playerSettingParam.bin.xfbin"));
    if (o.open(QIODevice::WriteOnly)) o.write(pspData);
    else { r.errors.append(QStringLiteral("无法写 PSP 碎片")); return r; } }

  // model_config.ini：Characode=原版 host，EnableRosterChange=false（用作者默认坐标）
  const QString iniPath = cfgDir + QStringLiteral("/model_config.ini");
  { QFile o(iniPath);
    if (o.open(QIODevice::WriteOnly | QIODevice::Text)) {
      QString iniTxt;
      iniTxt += QStringLiteral("[ModManager]\r\n");
      iniTxt += QStringLiteral("Characode=") + QString::fromUtf8(target.characode) + QStringLiteral("\r\n");
      iniTxt += QStringLiteral("Game=") + g + QStringLiteral("\r\n");
      iniTxt += QStringLiteral("EnableRosterChange=false\r\n");
      o.write(iniTxt.toUtf8());
    } }

  // nsc_mod.json（编译器判据）
  { QFile o(modDir + QStringLiteral("/nsc_mod.json"));
    if (o.open(QIODevice::WriteOnly | QIODevice::Text)) {
      o.write("{\n  \"kind\": \"add\",\n  \"name\": \"CRE moveset bind\",\n"
              "  \"version\": \"\",\n  \"needsCpk\": true,\n"
              "  \"globalOverrides\": false\n}\n");
    } }

  // 4) 启用：追加到 modlist.txt
  if (!modlistFile.isEmpty()) {
    QFile ml(modlistFile);
    QByteArray data;
    if (ml.open(QIODevice::ReadOnly)) { data = ml.readAll(); ml.close(); }
    if (!data.contains(('+' + modName).toUtf8())) {
      if (!data.endsWith('\n')) data.append('\n');
      data.append('+');
      data.append(modName.toUtf8());
      data.append('\n');
      if (ml.open(QIODevice::WriteOnly)) ml.write(data);
    }
  }

  r.modDir = modDir;
  r.modName = modName;
  r.ok = true;
  r.messages.append(QStringLiteral("已生成绑定模组: ") + modName);
  r.messages.append(QStringLiteral("目标: ") + QString::fromUtf8(target.characode) +
                    QStringLiteral(" 时装槽 ") + QString::number(target.costumeId));
  return r;
}

}  // namespace Roster
}  // namespace nsc
