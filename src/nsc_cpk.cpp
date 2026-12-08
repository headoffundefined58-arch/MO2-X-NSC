#include "nsc_cpk.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QResource>
#include <QSettings>
#include <QSet>
#include <QSharedPointer>
#include <QStringList>
#include <QThread>

#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif

namespace nsc {
namespace Cpk {

// ---------------------------------------------------------------------------
// XFBIN 参数表布局（与 param2.py 一致，已在官方源码佐证）：
//   BE32@0x10 = 头长度 H; SOF = 0x44 + H（部分表 characode 是 0x34 + H）
//   LE32@SOF = 版本(1000/1001/1002); LE32@SOF+4 = 记录数
//   记录区 = SOF+0x10, 每条 rec 字节
//   记录区后 = 字符串池（NUL 分隔 ASCII）
//   文件末 20 字节是固定尾部（有池表）
//   头部的「记录区+池」长度字段必须按新增字节数 bump
// ---------------------------------------------------------------------------
namespace {

constexpr int TAIL = 20;

struct TableSpec {
  int rec;
  std::vector<int> strFields;  // 字符串指针字段偏移；空但 hasPool=true 表示需探测
  bool hasPool;
  bool fieldsKnown;  // strFields 是官方定义（true）还是需要探测（false）
};

// 与 param2.py SPECS 完全一致
const std::map<QString, TableSpec>& specs()
{
  static const std::map<QString, TableSpec> s = {
      {"characterSelectParam.xfbin", {0x140, {0x00, 0x18, 0x28, 0x30, 0x38, 0x130}, true, true}},
      {"playerSettingParam.bin.xfbin", {0x040, {0x10, 0x20, 0x28}, true, true}},
      {"costumeParam.bin.xfbin", {0x028, {0x00, 0x10}, true, true}},
      {"afterAttachObject.xfbin", {0x068, {0x00, 0x08, 0x10, 0x18, 0x28, 0x30}, true, true}},
      {"appearanceAnm.xfbin", {0x0A0, {0x08}, true, true}},
      {"costumeBreakParam.xfbin", {0x020, {0x08}, true, true}},
      {"costumeBreakColorParam.xfbin", {0x044, {}, true, true}},
      {"skillCustomizeParam.xfbin", {0x1C8, {}, true, false}},
      {"spSkillCustomizeParam.xfbin", {0x070, {}, true, false}},
      {"skillIndexSettingParam.xfbin", {0x00C, {}, false, true}},
      {"supportActionParam.xfbin", {0x018, {}, false, true}},
      {"supportSkillRecoverySpeedParam.xfbin", {0x024, {}, false, true}},
      {"spTypeSupportParam.xfbin", {0x0B0, {}, true, false}},
      {"playerDoubleEffectParam.xfbin", {0x078, {}, true, false}},
      {"player_icon.xfbin", {0x028, {}, true, false}},
      {"awakeAura.xfbin", {0x048, {}, true, false}},
  };
  return s;
}

// 26 张官方表 -> data_win32 相对位置
struct TableRef {
  const char* name;
  const char* sub;
};
const std::vector<TableRef>& allTables()
{
  static const std::vector<TableRef> t = {
      {"characode.bin.xfbin", "spc"},
      {"duelPlayerParam.xfbin", "spc"},
      {"playerSettingParam.bin.xfbin", "spc"},
      {"skillCustomizeParam.xfbin", "spc"},
      {"spSkillCustomizeParam.xfbin", "spc"},
      {"skillIndexSettingParam.xfbin", "spc"},
      {"supportSkillRecoverySpeedParam.xfbin", "spc"},
      {"privateCamera.bin.xfbin", "spc"},
      {"characterSelectParam.xfbin", "ui/max/select"},
      {"costumeBreakParam.xfbin", "spc"},
      {"costumeBreakColorParam.xfbin", "spc"},
      {"costumeParam.bin.xfbin", "rpg/param"},
      {"player_icon.xfbin", "spc"},
      {"cmnparam.xfbin", "sound"},
      {"supportActionParam.xfbin", "spc"},
      {"awakeAura.xfbin", "spc"},
      {"appearanceAnm.xfbin", "spc"},
      {"afterAttachObject.xfbin", "spc"},
      {"playerDoubleEffectParam.xfbin", "spc"},
      {"spTypeSupportParam.xfbin", "spc"},
      {"pairSpSkillCombinationParam.xfbin", "spc"},
      {"conditionprm.bin.xfbin", "spc"},
      {"damageeff.bin.xfbin", "spc"},
      {"effectprm.bin.xfbin", "spc"},
      {"damageprm.bin.xfbin", "spc"},
      {"StageInfo.bin.xfbin", "stage"},
  };
  return t;
}

// 参与名单表合并的表
const std::vector<QString>& mergeTableNames()
{
  static const std::vector<QString> v = {
      "characode.bin.xfbin",
      "characterSelectParam.xfbin",
      "playerSettingParam.bin.xfbin",
      "costumeParam.bin.xfbin",
      "costumeBreakColorParam.xfbin",
      "costumeBreakParam.xfbin",
      "appearanceAnm.xfbin",
      "afterAttachObject.xfbin",
      "playerDoubleEffectParam.xfbin",
      "player_icon.xfbin",
      "skillCustomizeParam.xfbin",
      "spSkillCustomizeParam.xfbin",
      "skillIndexSettingParam.xfbin",
      "supportActionParam.xfbin",
      "supportSkillRecoverySpeedParam.xfbin",
      "spTypeSupportParam.xfbin",
  };
  return v;
}

QString fragSub(const QString& name)
{
  if (name == "characterSelectParam.xfbin") return QStringLiteral("ui/max/select");
  if (name == "costumeParam.bin.xfbin") return QStringLiteral("rpg/param");
  return QStringLiteral("spc");
}

// 追加后需要把 CharacodeID 字段改成新码的表（偏移都是 0x00）
bool needsCharField(const QString& name)
{
  static const QSet<QString> s = {
      "appearanceAnm.xfbin", "costumeBreakParam.xfbin",
      "playerDoubleEffectParam.xfbin", "player_icon.xfbin",
      "skillCustomizeParam.xfbin", "spSkillCustomizeParam.xfbin",
      "skillIndexSettingParam.xfbin", "supportActionParam.xfbin",
      "supportSkillRecoverySpeedParam.xfbin", "spTypeSupportParam.xfbin",
  };
  return s.contains(name);
}

// ---------------------------------------------------------------- 字节工具
quint32 be32(const QByteArray& b, int off)
{
  if (off < 0 || off + 4 > b.size()) return 0;
  quint32 v = 0;
  std::memcpy(&v, b.constData() + off, 4);
  return ((v & 0xFF) << 24) | ((v & 0xFF00) << 8) | ((v >> 24) & 0xFF) |
         ((v >> 8) & 0xFF00);
}
quint32 le32(const QByteArray& b, int off)
{
  if (off < 0 || off + 4 > b.size()) return 0;
  quint32 v = 0;
  std::memcpy(&v, b.constData() + off, 4);
  return v;
}
void putBE32(QByteArray& b, int off, quint32 v)
{
  if (off < 0 || off + 4 > b.size()) return;
  const uchar p[4] = {static_cast<uchar>(v >> 24), static_cast<uchar>(v >> 16),
                      static_cast<uchar>(v >> 8), static_cast<uchar>(v)};
  std::memcpy(b.data() + off, p, 4);
}
void putLE32(QByteArray& b, int off, quint32 v)
{
  if (off < 0 || off + 4 > b.size()) return;
  std::memcpy(b.data() + off, &v, 4);
}
void putI32(QByteArray& b, int off, qint32 v)
{
  putLE32(b, off, static_cast<quint32>(v));
}

/// 靠版本号定位参数区 SOF
int locateSof(const QByteArray& b, int* ver, int* count)
{
  for (int sof = 0x100; sof + 16 <= b.size() && sof < 0x400; sof += 4) {
    const quint32 v = le32(b, sof);
    if (v == 1000 || v == 1001 || v == 1002) {
      const quint32 c = le32(b, sof + 4);
      if (c > 0 && c < 40000) {
        if (ver) *ver = static_cast<int>(v);
        if (count) *count = static_cast<int>(c);
        return sof;
      }
    }
  }
  return -1;
}

/// 从偏移读 NUL 结尾的 ASCII 串；非可打印返回空
QByteArray stringAt(const QByteArray& b, int pos)
{
  if (pos < 0 || pos >= b.size()) return QByteArray();
  int e = pos;
  while (e < b.size() && b.at(e) != 0) ++e;
  if (e == b.size() || e == pos) return QByteArray();
  const QByteArray s = b.mid(pos, e - pos);
  for (char c : s) {
    const uchar u = static_cast<uchar>(c);
    if (u < 32 || u >= 127) return QByteArray();
  }
  return s;
}

/// 探测字符串指针字段（条目多，统计可靠）
std::vector<int> detectStringFields(const QByteArray& raw, int sof, int count, int rec)
{
  std::vector<int> out;
  const int entries = sof + 0x10;
  const qint64 poolLo = static_cast<qint64>(entries) + static_cast<qint64>(count) * rec;
  for (int fo = 0; fo + 4 <= rec; fo += 4) {
    int hit = 0;
    for (int i = 0; i < count; ++i) {
      const int p = entries + i * rec + fo;
      const quint32 off = le32(raw, p);
      if (!off || off > 0x01000000) continue;
      const qint64 t = static_cast<qint64>(p) + off;
      if (t < poolLo || t >= raw.size() - 2) continue;
      const uchar c = static_cast<uchar>(raw.at(static_cast<int>(t)));
      if (c >= 32 && c < 127) ++hit;
    }
    if (hit >= count * 0.9) out.push_back(fo);
  }
  return out;
}

/// 头部需 bump 的长度字段取值集合
QSet<quint32> sizeTargets(const QByteArray& base, int n, int rec, int poolLen)
{
  const quint32 b = static_cast<quint32>(n * rec);
  QSet<quint32> vals{b, b + 4, b + 8, b + 0x10, b + 0x14};
  if (poolLen > 0) {
    vals.insert(b + static_cast<quint32>(poolLen) + 0x10);
    vals.insert(b + static_cast<quint32>(poolLen) + 0x14);
  }
  QSet<quint32> out;
  for (quint32 v : vals) {
    if (v > 0) out.insert(v);
  }
  return out;
}

/// 合并一张表：base + frag -> out；返回新增记录数，失败返回 -1
int mergeTable(const QString& path, const QString& fragPath, const QString& outPath,
               QString* err, int suffixField = -1)
{
  QByteArray base, frag;
  {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { *err = "base open failed: " + path; return -1; }
    base = f.readAll();
  }
  {
    QFile f(fragPath);
    if (!f.open(QIODevice::ReadOnly)) { *err = "frag open failed: " + fragPath; return -1; }
    frag = f.readAll();
  }
  const auto it = specs().find(QFileInfo(path).fileName());
  if (it == specs().end()) { *err = "no spec: " + QFileInfo(path).fileName(); return -1; }
  const TableSpec& spec = it->second;

  int bver = 0, bn = 0, fver = 0, fn = 0;
  const int bsof = locateSof(base, &bver, &bn);
  const int fsof = locateSof(frag, &fver, &fn);
  if (bsof < 0 || fsof < 0) { *err = "locate failed: " + QFileInfo(path).fileName(); return -1; }

  const int rec = spec.rec;
  const int bEntries = bsof + 0x10;
  const int fEntries = fsof + 0x10;
  const qint64 bPool64 = static_cast<qint64>(bEntries) + static_cast<qint64>(bn) * rec;
  if (bPool64 >= base.size() || bPool64 < 0) {
    *err = "pool OOB: " + QFileInfo(path).fileName(); return -1;
  }
  const int bPool = static_cast<int>(bPool64);

  std::vector<int> sfields;
  if (spec.fieldsKnown) {
    sfields = spec.strFields;
  } else {
    sfields = detectStringFields(base, bsof, bn, rec);
  }

  const int delta = fn * rec;
  QByteArray entries = base.mid(bEntries, bPool - bEntries);
  // 基表所有字符串指针平移 delta
  for (int i = 0; i < bn; ++i) {
    for (int fo : sfields) {
      const int p = i * rec + fo;
      if (p + 4 > entries.size()) continue;
      const quint32 off = le32(entries, p);
      if (off && off < 0x01000000) putLE32(entries, p, off + static_cast<quint32>(delta));
    }
  }

  // 池字节（排除尾部 20 字节）
  const int tailLen = spec.hasPool ? TAIL : 0;
  const int poolEnd = base.size() - tailLen;
  if (poolEnd < bPool) { *err = "pool end bad: " + QFileInfo(path).fileName(); return -1; }
  const QByteArray poolBytes = base.mid(bPool, poolEnd - bPool);

  // 碎片记录 + 新字符串
  QByteArray fragEntries = frag.mid(fEntries, delta);
  QByteArray added;
  for (int i = 0; i < fn; ++i) {
    const int rb = i * rec;
    for (int fo : sfields) {
      const int p = rb + fo;
      if (p + 4 > fragEntries.size()) continue;
      const quint32 off = le32(fragEntries, p);
      if (!off) continue;
      const int src = fEntries + rb + fo + static_cast<int>(off);
      const QByteArray s = stringAt(frag, src);
      if (s.isEmpty()) continue;
      const int newPos = bPool + delta + poolBytes.size() + added.size();
      const qint64 rel = static_cast<qint64>(newPos) -
                         (static_cast<qint64>(bEntries) + static_cast<qint64>(bn + i) * rec + fo);
      putLE32(fragEntries, p, static_cast<quint32>(rel));
      added.append(s);
      // 官方 NSC 管理器给新角色的 CSP/PSP code 加 _000001 后缀
      if (fo == suffixField) added.append("_000001");
      added.append('\0');
    }
  }

  QByteArray out;
  out.reserve(bEntries + entries.size() + fragEntries.size() + poolBytes.size() +
              added.size() + tailLen);
  out.append(base.left(bEntries));
  out.append(entries);
  out.append(fragEntries);
  out.append(poolBytes);
  out.append(added);
  if (tailLen) out.append(base.right(tailLen));

  // 更新记录数
  putLE32(out, bsof + 4, static_cast<quint32>(bn + fn));

  // 更新头部长度字段
  // 与 param2.py 一致：size 字段里的 pool_len 是「原池长度」，不含新增串。
  // 早期错加 added.size() 导致两个大尺寸字段没被 bump → 游戏按旧长度读新表 → 卡加载。
  const int poolLen = poolBytes.size();
  const QSet<quint32> targets = sizeTargets(base, bn, rec, spec.hasPool ? poolLen : 0);
  const int d = delta + added.size();
  for (int o = 0x10; o <= bsof + 8; o += 4) {
    if (o + 4 > out.size()) break;
    const quint32 bev = be32(base, o);
    const quint32 lev = le32(base, o);
    if (targets.contains(bev)) putBE32(out, o, bev + static_cast<quint32>(d));
    if (targets.contains(lev) && lev != bev) putLE32(out, o, lev + static_cast<quint32>(d));
  }

  QFile fo(outPath);
  if (!fo.open(QIODevice::WriteOnly)) { *err = "write failed: " + outPath; return -1; }
  fo.write(out);
  return fn;
}

/// characode 表：追加 4 字节内联码（无版本号字段）
bool mergeCharacode(const QString& basePath, const QString& code, const QString& outPath,
                    QString* err)
{
  QByteArray b;
  {
    QFile f(basePath);
    if (!f.open(QIODevice::ReadOnly)) { *err = "characode base open failed"; return false; }
    b = f.readAll();
  }
  const int h = static_cast<int>(be32(b, 0x10));
  const int sof = 0x34 + h;
  if (sof + 8 > b.size()) { *err = "characode sof OOB"; return false; }
  const int n = static_cast<int>(le32(b, sof + 4));
  const int e = sof + 8;
  const int end = e + n * 8;
  if (end > b.size()) { *err = "characode entries OOB"; return false; }

  // 已存在则跳过
  QSet<QByteArray> exist;
  for (int i = 0; i < n; ++i) exist.insert(b.mid(e + i * 8, 4));
  QByteArray key(code.toUtf8());
  if (key.size() > 4) key = key.left(4);
  while (key.size() < 4) key.append('\0');
  if (exist.contains(key)) {
    QFile o(outPath);
    if (o.open(QIODevice::WriteOnly)) o.write(b);
    return true;
  }

  QByteArray out = b;
  out.insert(end, key + QByteArray(4, '\0'));
  // characode 是纯记录数组：SOF+4 = count，SOF-? 处只有一个 size 字段需要 +8。
  // 旧的 sizeTargets(b,n,8,0) 会误匹配多个字段 -> count 错、size 多加 -> 表损坏。
  putLE32(out, sof + 4, static_cast<quint32>(n + 1));
  // characode 表有两个 size 字段（实测基表 n=280）：
  //   BE32 = n*8 + 8 (0x8c8=2248) 和 n*8 + 4 (0x8c4=2244)，都在记录区之前。
  // 各 +8（新增一条记录），且只各改一次。旧的 sizeTargets 会误改别处。
  const int d = 8;
  int updated = 0;
  // 注意：必须包含 o == sof —— chunk 数据长度字段(n*8+4)就在 sof 处！
  // 之前的循环 `o < sof` 漏掉它，导致 xfbin 容器长度与实际数据不符 -> 表损坏。
  for (int o = 0x10; o <= sof; o += 4) {
    if (o + 4 > out.size()) break;
    const quint32 bev = be32(b, o);
    if (bev == static_cast<quint32>(n * 8 + 8) ||
        bev == static_cast<quint32>(n * 8 + 4)) {
      putBE32(out, o, bev + d);
      if (++updated >= 2) break;
    }
  }
  QFile o(outPath);
  if (!o.open(QIODevice::WriteOnly)) { *err = "characode write failed"; return false; }
  o.write(out);
  return true;
}

/// 读表记录数
int tableCount(const QString& path)
{
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return 0;
  const QByteArray b = f.readAll();
  int n = 0;
  const int sof = locateSof(b, nullptr, &n);
  if (sof >= 0) return n;
  const int h = static_cast<int>(be32(b, 0x10));
  return static_cast<int>(le32(b, 0x34 + h + 4));
}

/// 从碎片推断新角色码（对比基表 characode）。
/// 返回 {code, cid}：ADD 型 code 非空且是基表没有的新码；
/// 原版加服装型 code 为空，cid = 碎片 playerSettingParam 里已有的 CharacodeID。
struct CodeInfo {
  QString code;   ///< 新角色码（ADD 型非空）
  int cid = 0;    ///< CharacodeID
  bool isAdd = false;
};
CodeInfo fragCodeInfo(const QString& fragRoot, const QString& baseCharacode,
                      int baseCharCount)
{
  CodeInfo info;
  // 1) 读碎片 playerSettingParam 的 CharacodeID（+0x04）——两种类型都有
  const QString psp = fragRoot + QStringLiteral("/spc/playerSettingParam.bin.xfbin");
  if (QFileInfo::exists(psp)) {
    QByteArray b;
    { QFile f(psp); if (f.open(QIODevice::ReadOnly)) b = f.readAll(); }
    const int sof = locateSof(b, nullptr, nullptr);
    if (sof >= 0 && sof + 0x10 + 8 <= b.size()) {
      info.cid = static_cast<int>(le32(b, sof + 0x10 + 0x04));
    }
  }
  // 2a) 官方 tv.cs: Characode = 目录名（Characters/<code>/ 或 Models/<code>/）。
  // 新忍者 nsc 常不带 characode 碎片，只靠目录名声明新码（如 9nrq）。
  // 早期版本只从碎片 characode 读，导致所有新忍者被误判为"原版加服装"，
  // characode 不追加、PSP CharacodeID 用占位值 -> 建模错、角色乱。
  QDir fr(fragRoot);
  QString parentName = fr.dirName();
  // fragRootOf 可能返回 data/ 或 data.nsc_shadowed/（preparePayload 改名后），
  // 两种都要 cdUp 取到 code 目录名（Characters/9nrq）。
  if (parentName.compare(QStringLiteral("data"), Qt::CaseInsensitive) == 0 ||
      parentName.startsWith(QStringLiteral("data.nsc_shadowed"))) {
    fr.cdUp();
    parentName = fr.dirName();
  }
  if (!parentName.isEmpty() && parentName != QStringLiteral(".") &&
      parentName.length() <= 8 && parentName.length() >= 2) {
    bool printable = true;
    for (QChar ch : parentName) {
      const ushort u = ch.unicode();
      if (u < 32 || u >= 127) { printable = false; break; }
    }
    if (printable) {
      const QByteArray raw = parentName.toUtf8();
      // 判断是否在基表 characode 中；不在 => ADD 新忍者
      QFile f(baseCharacode);
      if (f.open(QIODevice::ReadOnly)) {
        const QByteArray bc = f.readAll();
        const int h = static_cast<int>(be32(bc, 0x10));
        const int sof = 0x34 + h;
        const int n = static_cast<int>(le32(bc, sof + 4));
        bool found = false;
        for (int i = 0; i < n; ++i) {
          if (bc.mid(sof + 8 + i * 8, 4).trimmed() == raw.left(4)) { found = true; break; }
        }
        if (!found) {
          info.code = parentName;
          info.isAdd = true;
          info.cid = baseCharCount + 1;
          return info;
        }
      }
    }
  }
  // 2b) 看碎片 characode 是否有基表没有的新码
  const QString p = fragRoot + QStringLiteral("/spc/characode.bin.xfbin");
  if (QFileInfo::exists(p) && QFileInfo::exists(baseCharacode)) {
    QByteArray b, q;
    { QFile f(baseCharacode); if (!f.open(QIODevice::ReadOnly)) return info; b = f.readAll(); }
    { QFile f(p); if (!f.open(QIODevice::ReadOnly)) return info; q = f.readAll(); }
    const int h = static_cast<int>(be32(b, 0x10));
    const int sof = 0x34 + h;
    const int n = static_cast<int>(le32(b, sof + 4));
    QSet<QByteArray> baseCodes;
    for (int i = 0; i < n; ++i) baseCodes.insert(b.mid(sof + 8 + i * 8, 4));
    const int h2 = static_cast<int>(be32(q, 0x10));
    const int sof2 = 0x34 + h2;
    const int n2 = static_cast<int>(le32(q, sof2 + 4));
    for (int i = 0; i < n2; ++i) {
      const QByteArray raw = q.mid(sof2 + 8 + i * 8, 4);
      if (baseCodes.contains(raw)) continue;
      bool printable = true;
      for (char c : raw) {
        const uchar u = static_cast<uchar>(c);
        if (u && (u < 32 || u >= 127)) { printable = false; break; }
      }
      if (printable) {
        QByteArray code = raw;
        while (code.size() > 1 && code.at(code.size() - 1) == 0) code.chop(1);
        info.code = QString::fromUtf8(code);
        info.isAdd = true;
        info.cid = baseCharCount + 1;  // ADD 型：新索引
        return info;
      }
    }
  }
  // 原版加服装：code 空，cid 用碎片里的现有值（如 2tnd=22）
  return info;
}

/// 连续相同值算一组
std::vector<int> groupIndex(const std::vector<qint32>& seq)
{
  std::vector<int> out;
  int gid = -1;
  qint32 prev = 0;
  bool first = true;
  for (qint32 v : seq) {
    if (first || v != prev) { ++gid; prev = v; first = false; }
    out.push_back(gid);
  }
  return out;
}

/// 读取启用模组名（只收 '+'）
QStringList enabledMods(const QString& basePath, const QString& profile)
{
  QStringList out;
  QFile f(basePath + QStringLiteral("/profiles/") + profile + QStringLiteral("/modlist.txt"));
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
  const QString text = QString::fromUtf8(f.readAll());
  for (const QString& raw : text.split(QLatin1Char('\n'))) {
    const QString line = raw.trimmed();
    if (line.startsWith(QLatin1Char('+'))) {
      const QString name = line.mid(1).trimmed();
      if (!name.isEmpty()) out.append(name);
    }
  }
  return out;
}

/// 找模组的参数碎片根，支持两类：
///   Characters/<id>/data.nsc_shadowed  —— ADD 新忍者（新 characode）
///   Models/<characode>/data.nsc_shadowed —— 原版忍者加服装（现有 characode）
QString fragRootOf(const QString& modDir)
{
  for (const QString& top : {QStringLiteral("Characters"), QStringLiteral("Models")}) {
    const QString root = modDir + QStringLiteral("/") + top;
    if (!QFileInfo(root).isDir()) continue;
    const QStringList subs = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& s : subs) {
      // 同时识别原始 nsc 展开的 data/ 与被停用的 data.nsc_shadowed/。
      // 早期只认后者，导致恢复成原始结构的模组（data/）完全不被编译。
      for (const QString& dn : {QStringLiteral("data"), QStringLiteral("data.nsc_shadowed")}) {
        const QString d = root + QStringLiteral("/") + s + QStringLiteral("/") + dn;
        if (QFileInfo(d + QStringLiteral("/spc/playerSettingParam.bin.xfbin")).isFile()) {
          return d;
        }
      }
    }
  }
  return QString();
}

/// 打包 CPK：调用 YACpkTool.exe。
/// 关键：YACpkTool 是 .NET 控制台程序，读 Console.CursorTop —— 必须满足两点：
///   1) CREATE_NEW_CONSOLE 给它真控制台；
///   2) 绝不重定向 stdout/stderr（QProcess 默认 Pipe，重定向后 .NET 拿不到
///      Console buffer，抛「句柄无效」）。实测：subprocess 不 capture_output +
///      CREATE_NEW_CONSOLE 成功；一旦 capture_output 就崩。
bool packCpk(const QString& yac, const QString& stage, const QString& cpk,
             QString* err)
{
  // 逐行对照官方 tv.cs RepackHelper.RunRepackProcess：
  //   UseShellExecute = true, CreateNoWindow = true, WindowStyle = Hidden
  //   Arguments = "\"{inputFolder}\""   （拖拽模式）
  // Qt QProcess 无法完全模拟 UseShellExecute，必须用 Win32 ShellExecuteW。
  if (QFileInfo::exists(cpk)) QFile::remove(cpk);
  const QString generated = stage + QStringLiteral(".cpk");
  if (QFileInfo::exists(generated)) QFile::remove(generated);

#ifdef Q_OS_WIN
  const QString args = QStringLiteral("\"") + stage + QStringLiteral("\"");
  const HINSTANCE ret = ::ShellExecuteW(
      nullptr, L"open", reinterpret_cast<const wchar_t*>(yac.utf16()),
      reinterpret_cast<const wchar_t*>(args.utf16()), nullptr, SW_HIDE);
  if (reinterpret_cast<quintptr>(ret) <= 32) {
    *err = "ShellExecute failed: " + QString::number(reinterpret_cast<quintptr>(ret));
    return false;
  }
  // 等待 <stage>.cpk 出现且稳定
  for (int i = 0; i < 360; ++i) {
    if (QFileInfo::exists(generated) && QFileInfo(generated).size() > 0) {
      QThread::msleep(200);
      break;
    }
    QThread::msleep(500);
  }
#else
  QProcess p;
  p.start(yac, QStringList{stage});
  p.waitForFinished(180000);
#endif
  if (!QFileInfo::exists(generated) || QFileInfo(generated).size() == 0) {
    *err = "YACpkTool produced no CPK";
    return false;
  }
  if (generated != cpk) {
    if (QFileInfo::exists(cpk)) QFile::remove(cpk);
    if (!QFile::rename(generated, cpk)) {
      if (!QFile::copy(generated, cpk)) {
        *err = "move generated CPK failed";
        return false;
      }
      QFile::remove(generated);
    }
  }
  return QFileInfo(cpk).size() > 0;
}

/// 散铺资源（跳过参数表——它们由 CPK 统一提供）
int scatterAssets(const QString& modDir, const QString& data32,
                  const QSet<QString>& paramNames, QStringList* errors)
{
  static const QSet<QString> skipDirs = {"data.nsc_shadowed", "Screenshots", "Resources",
                                         ".workbuddy", ".git", "__pycache__", "moddingapi"};
  static const QSet<QString> skipFiles = {"meta.ini", "thumbnail.png", "nsc_mod.json"};
  static const QSet<QString> assetRoots = {"spc", "spcload", "skill", "sound", "ui",
                                           "rpg", "effect", "pt", "bossNrt"};
  int n = 0;
  QDirIterator it(modDir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString src = it.next();
    const QFileInfo fi(src);
    if (skipDirs.contains(fi.fileName())) continue;
    // 路径中含跳过目录
    bool skip = false;
    const QString rel = QDir(modDir).relativeFilePath(src);
    const QStringList parts = rel.split(QLatin1Char('/'));
    for (const QString& part : parts) {
      if (skipDirs.contains(part) || part.startsWith(QStringLiteral("__nsc_expand_"))) {
        skip = true;
        break;
      }
    }
    if (skip) continue;
    if (skipFiles.contains(fi.fileName()) || paramNames.contains(fi.fileName())) continue;
    if (parts.isEmpty() || !assetRoots.contains(parts.first())) continue;
    const QString dst = data32 + QStringLiteral("/") + rel;
    QDir().mkpath(QFileInfo(dst).absolutePath());
    if (QFile::exists(dst)) QFile::remove(dst);
    if (QFile::copy(src, dst)) ++n;
    else errors->append("scatter failed: " + rel);
  }
  return n;
}

}  // namespace

/// 把 Qt 资源里的文件释放到磁盘（幂等，已存在且大小相同则跳过）。
/// 返回释放后的文件路径；失败返回空。
static QString releaseResource(const QString& qrcPath, const QString& outDir,
                               const QString& fileName)
{
  QDir().mkpath(outDir);
  const QString out = outDir + QStringLiteral("/") + fileName;
  QFile rf(qrcPath);
  if (!rf.open(QIODevice::ReadOnly)) return QString();
  const QByteArray data = rf.readAll();
  rf.close();
  if (QFileInfo::exists(out) && QFileInfo(out).size() == data.size()) return out;
  { QFile f(out); if (f.open(QIODevice::WriteOnly)) f.write(data); }
  return QFileInfo::exists(out) ? out : QString();
}

/// 释放内嵌的官方基表（9 张，353 条 select）。返回目录。
static QString releaseBaseTables(const QString& work)
{
  const QString dir = work + QStringLiteral("/official_base");
  QDir().mkpath(dir);
  // 26 张官方基表（NSC 管理器 ParamFiles/NSC 的完整集合）
  QDirIterator it(QStringLiteral(":/nsc/official"), QStringList{QStringLiteral("*.xfbin")},
                  QDir::Files, QDirIterator::Subdirectories);
  int n = 0;
  while (it.hasNext()) {
    const QString qrc = it.next();
    const QString name = QFileInfo(qrc).fileName();
    if (!releaseResource(qrc, dir, name).isEmpty()) ++n;
  }
  return n >= 20 ? dir : QString();
}

/// 安装 moddingapi/param/NSC 的 11 个 API 表（官方 InstallModdingAPI 步骤）。
/// 优先从内嵌资源释放；没有则从 toolchain 目录复制。
static void installApiParams(const QString& gameRoot, const QString& basePath)
{
  const QString dst = gameRoot + QStringLiteral("/moddingapi/param/NSC");
  QDir().mkpath(dst);
  QDirIterator it(QStringLiteral(":/nsc/api/NSC"), QDir::Files);
  while (it.hasNext()) {
    const QString qrc = it.next();
    releaseResource(qrc, dst, QFileInfo(qrc).fileName());
  }
  // fallback: 从 toolchain 复制
  if (QDir(dst).entryList(QDir::Files).isEmpty()) {
    const QString src = basePath + QStringLiteral("/mod-tools/toolchain") +
                        QStringLiteral("/nsc_2.0.1.1_ex/net10.0-windows10.0.26100.0") +
                        QStringLiteral("/ModdingAPIFiles/moddingapi/param/NSC");
    QDirIterator it2(src, QDir::Files);
    while (it2.hasNext()) {
      const QString f = it2.next();
      QFile::copy(f, dst + QStringLiteral("/") + QFileInfo(f).fileName());
    }
  }
}

/// 释放内嵌的 CPK 打包工具（YACpkTool.exe + CpkMaker.dll）。返回 exe 路径。
static QString releasePacker(const QString& work)
{
  const QString dir = work + QStringLiteral("/packer");
  const QString exe = releaseResource(QStringLiteral(":/nsc/tools/YACpkTool.exe"),
                                      dir, QStringLiteral("YACpkTool.exe"));
  if (exe.isEmpty()) return QString();
  releaseResource(QStringLiteral(":/nsc/tools/CpkMaker.dll"),
                  dir, QStringLiteral("CpkMaker.dll"));
  return exe;
}

QString findToolchain(const QString& basePath)
{
  // basePath 是 MO2 实例根（可能含 NARUTO X BORUTO 子目录）
  const QString candidate = basePath + QStringLiteral("/mod-tools/toolchain") +
                            QStringLiteral("/nsc_2.0.1.1_ex/net10.0-windows10.0.26100.0") +
                            QStringLiteral("/ParamFiles/NSC");
  if (QFileInfo(candidate + QStringLiteral("/characterSelectParam.xfbin")).isFile()) {
    return candidate;
  }
  // 从 <MO2>/NARUTO X BORUTO 回到 MO2 根
  const QFileInfo bi(basePath);
  const QString parent = bi.absolutePath();
  const QString candidate2 = parent + QStringLiteral("/mod-tools/toolchain") +
                             QStringLiteral("/nsc_2.0.1.1_ex/net10.0-windows10.0.26100.0") +
                             QStringLiteral("/ParamFiles/NSC");
  if (QFileInfo(candidate2 + QStringLiteral("/characterSelectParam.xfbin")).isFile()) {
    return candidate2;
  }
  return QString();
}

QString findYacCpkTool(const QString& basePath)
{
  const QStringList roots = {
      basePath + QStringLiteral("/mod-tools/toolchain"),
      QFileInfo(basePath).absolutePath() + QStringLiteral("/mod-tools/toolchain")};
  for (const QString& root : roots) {
    if (!QFileInfo(root).isDir()) continue;
    QDirIterator it(root, QStringList{QStringLiteral("YACpkTool.exe")},
                    QDir::Files, QDirIterator::Subdirectories);
    if (it.hasNext()) return it.next();
  }
  return QString();
}

/// 官方 NSC 管理器的 Costume Mod 关键步骤：把新服装模型名写进
/// duelPlayerParam 对应角色记录的第一个空服装槽。
/// 布局（来自官方 DuelPlayerParamEditorViewModel.OpenFile）：
///   SOF = 68 + be32(16); count = be32(36)-1
///   rec x: ptr = SOF + 808*x
///   base[c] 在 ptr+8+8*c（内联 8 字节字符串，20 个槽）
///   awake[c] 在 ptr+168+8*c
static void patchCostumeSlot(const QString& tablePath, const QString& characode,
                             const QString& baseModel, const QString& awakeModel,
                             QStringList* errors)
{
  QFile f(tablePath);
  if (!f.open(QIODevice::ReadWrite)) return;
  QByteArray d = f.readAll();
  if (d.size() < 0x100) return;
  auto be32 = [&](int o) -> quint32 {
    if (o + 4 > d.size()) return 0;
    return (static_cast<quint32>(static_cast<uchar>(d[o])) << 24) |
           (static_cast<quint32>(static_cast<uchar>(d[o+1])) << 16) |
           (static_cast<quint32>(static_cast<uchar>(d[o+2])) << 8) |
           static_cast<quint32>(static_cast<uchar>(d[o+3]));
  };
  const int sof = 68 + static_cast<int>(be32(0x10));
  const int count = static_cast<int>(be32(0x24)) - 1;
  auto strAt = [&](int o) -> QString {
    if (o < 0 || o >= d.size()) return QString();
    int e = o;
    while (e < d.size() && d[e] != 0) ++e;
    return QString::fromLatin1(d.mid(o, e - o));
  };
  for (int x = 0; x < count; ++x) {
    const int ptr = sof + 808 * x;
    if (ptr + 344 > d.size()) break;
    if (strAt(ptr) != characode) continue;
    // base 槽
    if (!baseModel.isEmpty()) {
      for (int c = 0; c < 20; ++c) {
        const int off = ptr + 8 + 8 * c;
        if (strAt(off).isEmpty()) {
          QByteArray v(8, '\0');
          const QByteArray nm = baseModel.toLatin1().left(7);
          std::memcpy(v.data(), nm.constData(), nm.size());
          std::memcpy(d.data() + off, v.constData(), 8);
          break;
        }
      }
    }
    // awake 槽
    if (!awakeModel.isEmpty()) {
      for (int c = 0; c < 20; ++c) {
        const int off = ptr + 168 + 8 * c;
        if (strAt(off).isEmpty()) {
          QByteArray v(8, '\0');
          const QByteArray nm = awakeModel.toLatin1().left(7);
          std::memcpy(v.data(), nm.constData(), nm.size());
          std::memcpy(d.data() + off, v.constData(), 8);
          break;
        }
      }
    }
    f.seek(0);
    f.write(d);
    f.close();
    return;
  }
  if (errors) errors->append("costume slot: characode " + characode + " not found");
  f.close();
}

Result compile(const QString& basePath, const QString& profile,
               const QString& gameRoot, const QString& backupRoot)
{
  Result r;
  // 工作目录（先建，用于释放内嵌资源）
  const QString work = backupRoot + QStringLiteral("/nsc_compile");
  QDir().mkpath(work);

  // 基表：优先用内嵌的官方 353 条表（含全部原版角色）；失败回退 toolchain
  QString tc = releaseBaseTables(work);
  if (tc.isEmpty()) {
    tc = findToolchain(basePath);
    r.errors.append("embedded base tables unavailable, fell back to toolchain");
  }
  if (tc.isEmpty()) {
    r.errors.append("no base tables available");
    return r;
  }

  const QStringList mods = enabledMods(basePath, profile);
  const QString rosterWork = work + QStringLiteral("/roster");
  if (QFileInfo(rosterWork).isDir()) QDir(rosterWork).removeRecursively();
  QDir().mkpath(rosterWork);

  // 找启用的模组（ADD 新忍者 + 原版加服装）
  struct AddMod {
    QString name;
    QString dir;
    QString frag;
    CodeInfo code;
  };
  std::vector<AddMod> addMods;
  const int baseCharCount = tableCount(tc + QStringLiteral("/characode.bin.xfbin"));
  for (const QString& name : mods) {
    const QString md = basePath + QStringLiteral("/mods/") + name;
    if (!QFileInfo(md).isDir()) continue;
    // 判据：只有带原始 data/ 碎片（非 .nsc_shadowed）的才是 NSC 源。
    // 散铺型模组（伊鲁卡/猿飞日斩）只有 data.nsc_shadowed/，绝不能混进编译。
    // 注意 mod_config.ini 会被 MO2 删除，不可靠，必须用此内容判据。
    bool hasRawData = false;
    for (const QString& top : {QStringLiteral("Characters"), QStringLiteral("Models")}) {
      QDir root(md + QStringLiteral("/") + top);
      for (const QString& d : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (QFileInfo::exists(root.filePath(d) + QStringLiteral("/data/spc/playerSettingParam.bin.xfbin")) ||
            QFileInfo::exists(root.filePath(d) + QStringLiteral("/data.nsc_shadowed/spc/playerSettingParam.bin.xfbin"))) {
          hasRawData = true; break;
        }
      }
      if (hasRawData) break;
    }
    if (!hasRawData) continue;
    const QString frag = fragRootOf(md);
    if (frag.isEmpty()) continue;
    const CodeInfo ci = fragCodeInfo(frag, tc + QStringLiteral("/characode.bin.xfbin"),
                                     baseCharCount);
    // ADD 型必须有新码；原版加服装型必须有合法 CID（>0 且 <= 基表角色数）
    if (!ci.isAdd && (ci.cid <= 0 || ci.cid > baseCharCount + 8)) continue;
    addMods.push_back({name, md, frag, ci});
  }
  r.addMods = static_cast<int>(addMods.size());

  // 当前名单表映射：表名 -> 路径（初始都是基表）
  std::map<QString, QString> cur;
  for (const QString& t : mergeTableNames()) {
    const QString src = tc + QStringLiteral("/") + t;
    if (QFileInfo::exists(src)) cur[t] = src;
  }
  int nextId = baseCharCount + 1;
  int seq = 0;

  for (const AddMod& m : addMods) {
    // ADD 型按序分配新索引；原版加服装用碎片自带的现有 CID
    const int cid = m.code.isAdd ? nextId++ : m.code.cid;
    // characode：只有 ADD 新忍者才追加；原版加服装不动 characode
    if (m.code.isAdd && !m.code.code.isEmpty()) {
      ++seq;
      const QString dst = rosterWork + QStringLiteral("/s") +
                          QString::number(seq, 10).rightJustified(3, QLatin1Char('0')) +
                          QStringLiteral("/characode.bin.xfbin");
      QDir().mkpath(QFileInfo(dst).absolutePath());
      QString err;
      if (!mergeCharacode(cur["characode.bin.xfbin"], m.code.code, dst, &err)) {
        r.errors.append(m.name + ": " + err);
        continue;
      }
      cur["characode.bin.xfbin"] = dst;
    }
    // playerSettingParam
    std::vector<qint32> pspIds;
    {
      const QString t = QStringLiteral("playerSettingParam.bin.xfbin");
      const QString fp = m.frag + QStringLiteral("/") + fragSub(t) + QStringLiteral("/") + t;
      if (QFileInfo::exists(fp)) {
        ++seq;
        const QString dst = rosterWork + QStringLiteral("/s") +
                            QString::number(seq, 10).rightJustified(3, QLatin1Char('0')) +
                            QStringLiteral("/") + t;
        QDir().mkpath(QFileInfo(dst).absolutePath());
        const int before = tableCount(cur[t]);
        QString err;
        const int added = mergeTable(cur[t], fp, dst, &err, 0x10);
        if (added < 0) { r.errors.append(m.name + " psp: " + err); }
        else {
          // 修正 PSP 字段
          QByteArray b;
          { QFile f(dst); f.open(QIODevice::ReadOnly); b = f.readAll(); }
          // 基表的最大 PSP_ID
          int maxId = 0;
          {
            QFile f(cur[t]);
            if (f.open(QIODevice::ReadOnly)) {
              const QByteArray bb = f.readAll();
              int sof = locateSof(bb, nullptr, nullptr);
              if (sof >= 0) {
                const int ent = sof + 0x10;
                for (int i = 0; i < before; ++i) {
                  const qint32 id = static_cast<qint32>(le32(bb, ent + i * 0x40));
                  if (id > maxId) maxId = id;
                }
              }
            }
          }
          const int first = maxId + 1;
          int sof = locateSof(b, nullptr, nullptr);
          if (sof >= 0) {
            const int ent = sof + 0x10;
            const int after = tableCount(dst);
            for (int i = before; i < after; ++i) {
              const int e = ent + i * 0x40;
              const qint32 pid = maxId + 1 + (i - before);
              pspIds.push_back(pid);
              putI32(b, e + 0x00, pid);
              putI32(b, e + 0x04, cid);
              // 原版加服装：碎片的 CostumeID(+0x08) 和 MainPSP_ID(+0x34)
              // 是作者写好的正确值（2tnd: 1 / 54），必须保留。
              // 早期错误地把 +0x34 改成新 PSP_ID → 游戏找不到主 PSP → 服装不显示。
              // 只有 ADD 新忍者才需要重设这些字段（其碎片值通常是 -1）。
              if (m.code.isAdd) {
                putI32(b, e + 0x30, -1);
                const qint32 main = static_cast<qint32>(le32(b, e + 0x34));
                if (main == -1) putI32(b, e + 0x34, first);
              }
            }
            QFile o(dst);
            if (o.open(QIODevice::WriteOnly)) o.write(b);
          }
          cur[t] = dst;
          r.fragmentsMerged++;
          r.recordsAdded += added;
        }
      }
    }
    // costumeParam / costumeBreakColorParam（按原 PSP 分组重映射）
    for (const QString t : {QStringLiteral("costumeParam.bin.xfbin"),
                            QStringLiteral("costumeBreakColorParam.xfbin")}) {
      const QString fp = m.frag + QStringLiteral("/") + fragSub(t) + QStringLiteral("/") + t;
      if (!QFileInfo::exists(fp) || pspIds.empty()) continue;
      ++seq;
      const QString dst = rosterWork + QStringLiteral("/s") +
                          QString::number(seq, 10).rightJustified(3, QLatin1Char('0')) +
                          QStringLiteral("/") + t;
      QDir().mkpath(QFileInfo(dst).absolutePath());
      QString err;
      const int added = mergeTable(cur[t], fp, dst, &err);
      if (added < 0) { r.errors.append(m.name + " " + t + ": " + err); continue; }
      // 分组重映射
      {
        QByteArray b;
        { QFile f(dst); f.open(QIODevice::ReadOnly); b = f.readAll(); }
        QByteArray fq;
        { QFile f(fp); f.open(QIODevice::ReadOnly); fq = f.readAll(); }
        const int rec = specs().at(t).rec;
        const int fo = (t == QStringLiteral("costumeParam.bin.xfbin")) ? 0x0C : 0x00;
        int fsof = locateSof(fq, nullptr, nullptr);
        int fn = tableCount(fp);
        std::vector<qint32> seqv;
        if (fsof >= 0) {
          for (int i = 0; i < fn; ++i)
            seqv.push_back(static_cast<qint32>(le32(fq, fsof + 0x10 + i * rec + fo)));
        }
        const std::vector<int> gi = groupIndex(seqv);
        const int before = tableCount(cur[t]);
        int sof = locateSof(b, nullptr, nullptr);
        if (sof >= 0) {
          for (size_t k = 0; k < gi.size(); ++k) {
            if (gi[k] >= 0 && static_cast<size_t>(gi[k]) < pspIds.size()) {
              putI32(b, sof + 0x10 + (before + static_cast<int>(k)) * rec + fo,
                     pspIds[gi[k]]);
            }
          }
          QFile o(dst);
          if (o.open(QIODevice::WriteOnly)) o.write(b);
        }
      }
      cur[t] = dst;
      r.fragmentsMerged++;
      r.recordsAdded += added;
    }
    // characterSelectParam
    {
      const QString t = QStringLiteral("characterSelectParam.xfbin");
      const QString fp = m.frag + QStringLiteral("/") + fragSub(t) + QStringLiteral("/") + t;
      if (QFileInfo::exists(fp)) {
        ++seq;
        const QString dst = rosterWork + QStringLiteral("/s") +
                            QString::number(seq, 10).rightJustified(3, QLatin1Char('0')) +
                            QStringLiteral("/") + t;
        QDir().mkpath(QFileInfo(dst).absolutePath());
        QString err;
        const int added = mergeTable(cur[t], fp, dst, &err, 0x00);
        if (added < 0) { r.errors.append(m.name + " select: " + err); }
        else if (!m.code.isAdd) {
          // 原版加服装：保留碎片作者写的 Page/Slot/CostumeIndex + CSP_code。
          // mergeTable 已经把新记录的字段原样追加进来，无需重分配槽位。
          cur[t] = dst;
          r.fragmentsMerged++;
          r.recordsAdded += added;
        }
        else {
          // ADD 新忍者：Page = 最大页, Slot = 第一个空槽
          QByteArray b;
          { QFile f(dst); f.open(QIODevice::ReadOnly); b = f.readAll(); }
          const int sof = locateSof(b, nullptr, nullptr);
          const int before = tableCount(cur[t]);
          const int after = tableCount(dst);
          if (sof >= 0) {
            const int ent = sof + 0x10;
            QSet<QPair<int, int>> used;
            int page = 0;
            for (int i = 0; i < before; ++i) {
              const int e = ent + i * 0x140;
              const int pg = static_cast<int>(le32(b, e + 0x08));
              const int sl = static_cast<int>(le32(b, e + 0x0C));
              used.insert(qMakePair(pg, sl));
              if (pg > page) page = pg;
            }
            // 每页最多 12 槽（官方选人界面）。slot 越界必须换页，
            // 否则新忍者挤进最后一页的 slot 13+ -> 选人后卡死 / 覆盖原版角色。
            int slot = 1;
            while (used.contains(qMakePair(page, slot))) {
              ++slot;
              if (slot > 12) { ++page; slot = 1; }
            }
            for (int i = before; i < after; ++i) {
              const int e = ent + i * 0x140;
              putLE32(b, e + 0x08, static_cast<quint32>(page));
              putLE32(b, e + 0x0C, static_cast<quint32>(slot));
              putLE32(b, e + 0x10, static_cast<quint32>(i - before));
            }
            QFile o(dst);
            if (o.open(QIODevice::WriteOnly)) o.write(b);
          }
          cur[t] = dst;
          r.fragmentsMerged++;
          r.recordsAdded += added;
        }
      }
    }
    // 其余技能/外观表
    for (const QString& t : mergeTableNames()) {
      if (t == QStringLiteral("characode.bin.xfbin") ||
          t == QStringLiteral("playerSettingParam.bin.xfbin") ||
          t == QStringLiteral("costumeParam.bin.xfbin") ||
          t == QStringLiteral("costumeBreakColorParam.xfbin") ||
          t == QStringLiteral("characterSelectParam.xfbin")) {
        continue;
      }
      const QString fp = m.frag + QStringLiteral("/") + fragSub(t) + QStringLiteral("/") + t;
      if (!QFileInfo::exists(fp)) continue;
      ++seq;
      const QString dst = rosterWork + QStringLiteral("/s") +
                          QString::number(seq, 10).rightJustified(3, QLatin1Char('0')) +
                          QStringLiteral("/") + t;
      QDir().mkpath(QFileInfo(dst).absolutePath());
      QString err;
      const int added = mergeTable(cur[t], fp, dst, &err);
      if (added < 0) { r.errors.append(m.name + " " + t + ": " + err); continue; }
      if (needsCharField(t)) {
        QByteArray b;
        { QFile f(dst); f.open(QIODevice::ReadOnly); b = f.readAll(); }
        const int sof = locateSof(b, nullptr, nullptr);
        const int before = tableCount(cur[t]);
        const int after = tableCount(dst);
        const int rec = specs().at(t).rec;
        if (sof >= 0) {
          for (int i = before; i < after; ++i)
            putI32(b, sof + 0x10 + i * rec + 0x00, cid);
          QFile o(dst);
          if (o.open(QIODevice::WriteOnly)) o.write(b);
        }
      }
      cur[t] = dst;
      r.fragmentsMerged++;
      r.recordsAdded += added;
    }

    // Costume Mod（Models/ 型）：官方 NSC 管理器会改 duelPlayerParam 的服装槽，
    // 把 model_config.ini 的 BaseModel/AwakeModel 写进角色第一个空槽。
    if (m.frag.contains(QStringLiteral("/Models/"))) {
      QString cfg;
      QDirIterator ci(m.dir, QStringList{QStringLiteral("model_config.ini")},
                      QDir::Files, QDirIterator::Subdirectories);
      if (ci.hasNext()) cfg = ci.next();
      if (!cfg.isEmpty()) {
        QSettings ini(cfg, QSettings::IniFormat);
        const QString cc = ini.value(QStringLiteral("ModManager/Characode")).toString();
        const QString bm = ini.value(QStringLiteral("ModManager/BaseModel")).toString();
        const QString am = ini.value(QStringLiteral("ModManager/AwakeModel")).toString();
        if (!cc.isEmpty() && !bm.isEmpty()) {
          // 必须 patch 合并后的表（cur），不是基表 tc —— 否则 stage 用 cur 覆盖，patch 丢失。
          const QString dpKey = QStringLiteral("duelPlayerParam.xfbin");
          QString dpTarget = cur.count(dpKey) ? cur[dpKey] : (tc + QStringLiteral("/") + dpKey);
          if (dpTarget != tc + QStringLiteral("/") + dpKey) {
            QString dpPatched = rosterWork + QStringLiteral("/dp_patched_") +
                                QString::number(seq, 10) + QStringLiteral(".xfbin");
            QFile::remove(dpPatched);
            if (QFile::copy(dpTarget, dpPatched)) {
              patchCostumeSlot(dpPatched, cc, bm, am, &r.errors);
              cur[dpKey] = dpPatched;
            }
          } else {
            patchCostumeSlot(dpTarget, cc, bm, am, &r.errors);
          }
        }
      }
    }
  }

  // 组装 stage：只放 9 张官方覆盖表（与 NSC 官方 CPK 结构一致）。
  // 其余表用游戏本体的，不覆盖 —— 否则会丢原版角色（如宇智波无名）。
  const QString stage = work + QStringLiteral("/param_files");
  if (QFileInfo(stage).isDir()) QDir(stage).removeRecursively();
  int staged = 0;
  QSet<QString> paramNames;
  for (const TableRef& tr : allTables()) {
    const QString name = QString::fromUtf8(tr.name);
    paramNames.insert(name);
    // 全部 26 张官方表都打包（与 NSC 管理器一致）
    if (!QFileInfo::exists(tc + QStringLiteral("/") + name)) continue;
    const QString src = cur.count(name) ? cur[name] : (tc + QStringLiteral("/") + name);
    if (!QFileInfo::exists(src)) continue;
    const QString dst = stage + QStringLiteral("/data/") + QString::fromUtf8(tr.sub) +
                        QStringLiteral("/") + name;
    QDir().mkpath(QFileInfo(dst).absolutePath());
    if (QFile::copy(src, dst)) ++staged;
  }

  // 官方 NSC 管理的 param_files.cpk 除 26 张参数表外，还包含
  // data/message/WIN64/<lang>/messageInfo.bin.xfbin 共 15 个语言文本（约 48MB）。
  // 缺这些文件游戏读不到文本 -> 启动黑屏。从 toolchain 的 ParamFiles/NSC
  // 复制到 stage，一起打进 CPK。
  {
    QString msgSrc = tc + QStringLiteral("/message/WIN64");
    const QString tcRel = QStringLiteral("/mod-tools/toolchain") +
        QStringLiteral("/nsc_2.0.1.1_ex/net10.0-windows10.0.26100.0/ParamFiles/NSC/message/WIN64");
    if (!QFileInfo(msgSrc).isDir() &&
        QFileInfo(basePath + tcRel).isDir()) msgSrc = basePath + tcRel;
    if (!QFileInfo(msgSrc).isDir() &&
        QFileInfo(QFileInfo(basePath).absolutePath() + tcRel).isDir()) {
      msgSrc = QFileInfo(basePath).absolutePath() + tcRel;
    }
    if (QFileInfo(msgSrc).isDir()) {
      QDirIterator mi(msgSrc, QStringList{QStringLiteral("messageInfo.bin.xfbin")},
                      QDir::Files, QDirIterator::Subdirectories);
      int nmsg = 0;
      while (mi.hasNext()) {
        const QString src = mi.next();
        const QString rel = QDir(msgSrc).relativeFilePath(src);
        const QString dst = stage + QStringLiteral("/data/message/WIN64/") + rel;
        QDir().mkpath(QFileInfo(dst).absolutePath());
        if (QFile::copy(src, dst)) ++nmsg;
      }
      r.tablesStaged += nmsg;
    } else {
      r.errors.append(QStringLiteral("message/WIN64 not found under toolchain; CPK will lack game text"));
    }
  }
  r.tablesStaged = staged;

  // 打包 CPK（内嵌工具，CREATE_NEW_CONSOLE + 不重定向输出）
  QString yac = releasePacker(work);
  if (yac.isEmpty()) yac = findYacCpkTool(basePath);
  if (yac.isEmpty()) {
    r.errors.append("CPK packer not available");
    return r;
  }
  const QString cpk = work + QStringLiteral("/param_files.cpk");
  QString packErr;
  if (!packCpk(yac, stage, cpk, &packErr)) {
    r.errors.append("CPK pack failed: " + packErr);
    return r;
  }
  r.cpkPath = cpk;

  // 资源：按官方 NSC 流程打包进 data_win32_modmanager.cpk（prio 0x21），
  // 绝不散铺到游戏根 data_win32 —— 用户明确要求那里保持干净（VFS 会异常）。
  // 源：模组的 Resources/Files/data/* -> CPK 内 data/*
  const QString assetStage = work + QStringLiteral("/data_win32_modmanager");
  if (QFileInfo(assetStage).isDir()) QDir(assetStage).removeRecursively();
  QDir().mkpath(assetStage);
  int assetFiles = 0;
  // 资源收集：v3.7.5 起 preparePayload 跳过 NSC 源（保留原始结构），
  // 资源在 Resources/Files/data/<root>/*；但老的散铺模组资源已在模组根，
  // 所以两个根都要扫，映射到 CPK 内 data/<root>/*。
  static const QSet<QString> aRoots = {"spc", "spcload", "skill", "sound", "ui",
                                       "rpg", "effect", "pt", "bossNrt"};
  for (const AddMod& m : addMods) {
    // 两个收集根：(扫描根, 相对CPK数据的前缀)
    QList<QPair<QString, QString>> roots;
    roots.append(qMakePair(m.dir + QStringLiteral("/Resources/Files/data"), QString()));
    roots.append(qMakePair(m.dir, QString()));
    for (const auto& rp : roots) {
      const QString scanRoot = rp.first;
      if (!QFileInfo(scanRoot).isDir()) continue;
      QDirIterator ai(scanRoot, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
      while (ai.hasNext()) {
        const QString src = ai.next();
        const QString rel = QDir(scanRoot).relativeFilePath(src);
        const QStringList parts = rel.split(QLatin1Char('/'));
        if (parts.isEmpty() || !aRoots.contains(parts.first())) continue;
        if (paramNames.contains(QFileInfo(src).fileName())) continue;
        bool skip = false;
        for (const QString& part : parts) {
          if (part == QStringLiteral("Resources") || part == QStringLiteral("data.nsc_shadowed") ||
              part == QStringLiteral("moddingapi") || part == QStringLiteral("data")) {
            skip = true; break;
          }
        }
        if (skip) continue;
        const QString dst = assetStage + QStringLiteral("/data/") + rel;
        QDir().mkpath(QFileInfo(dst).absolutePath());
        if (QFile::exists(dst)) continue;
        if (QFile::copy(src, dst)) ++assetFiles;
        else r.errors.append("asset copy failed: " + m.name + " " + rel);
      }
    }
  }
  r.assetsScattered = assetFiles;
  if (assetFiles > 0) {
    const QString assetCpk = work + QStringLiteral("/data_win32_modmanager.cpk");
    QString packErr2;
    if (packCpk(yac, assetStage, assetCpk, &packErr2)) {
      const QString apiDir = gameRoot + QStringLiteral("/moddingapi/mods/base_game");
      QDir().mkpath(apiDir);
      QFile::remove(apiDir + QStringLiteral("/data_win32_modmanager.cpk"));
      QFile::copy(assetCpk, apiDir + QStringLiteral("/data_win32_modmanager.cpk"));
      QFile inf(apiDir + QStringLiteral("/data_win32_modmanager.cpk.info"));
      if (inf.open(QIODevice::WriteOnly)) {
        const uchar d[8] = {0x21, 0, 0, 0, 1, 0, 0, 0};
        inf.write(reinterpret_cast<const char*>(d), 8);
      }
    } else {
      r.errors.append("asset CPK pack failed: " + packErr2);
    }
  }

  // 安装 API 表（官方 InstallModdingAPI）
  installApiParams(gameRoot, basePath);

  // 部署 CPK + info 到 moddingapi（用户的约束：CPK 只能在这里或资产包里）
  const QString api = gameRoot + QStringLiteral("/moddingapi/mods/base_game");
  QDir().mkpath(api);
  if (QFileInfo::exists(api + QStringLiteral("/param_files.cpk")))
    QFile::remove(api + QStringLiteral("/param_files.cpk"));
  QFile::copy(cpk, api + QStringLiteral("/param_files.cpk"));
  QFile info(api + QStringLiteral("/param_files.cpk.info"));
  if (info.open(QIODevice::WriteOnly)) {
    const uchar d[8] = {0x22, 0, 0, 0, 1, 0, 0, 0};
    info.write(reinterpret_cast<const char*>(d), 8);
  }
  // 官方固定 CPK（resources_modmanager / cpk_assets）：内容与模组无关，
  // 由官方管理器编译产物提供模板，幂等复制到游戏根。
  {
    const QString tpl = basePath + QStringLiteral("/mod-tools/official_output");
    const struct { const char* name; uchar prio; } fixed[] = {
        {"resources_modmanager.cpk", 0x1F},
        {"cpk_assets.cpk", 0x20},
    };
    for (const auto& f : fixed) {
      const QString src = tpl + QStringLiteral("/") + QString::fromLatin1(f.name);
      const QString dst = api + QStringLiteral("/") + QString::fromLatin1(f.name);
      if (QFileInfo::exists(src) && (!QFileInfo::exists(dst) ||
          QFileInfo(src).size() != QFileInfo(dst).size())) {
        QFile::remove(dst);
        QFile::copy(src, dst);
      }
      QFile fi(dst + QStringLiteral(".info"));
      if (fi.open(QIODevice::WriteOnly)) {
        const uchar d[8] = {f.prio, 0, 0, 0, 1, 0, 0, 0};
        fi.write(reinterpret_cast<const char*>(d), 8);
      }
    }
  }
  r.ok = true;
  return r;
}

}  // namespace Cpk
}  // namespace nsc
