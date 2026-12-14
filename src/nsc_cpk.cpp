#include "nsc_cpk.h"
#include "nsc_roster.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QMap>
#include <QProcess>
#include <QResource>
#include <QSettings>
#include <QSet>
#include <QSharedPointer>
#include <QStringList>
#include <QThread>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <map>
#include <utility>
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
// 生效路径已由官方基表 + 21:24 好产物逐字节坐实的常量。
constexpr int REC_SIZE = 0x140;
constexpr int STR_FIELDS[] = {0x00, 0x18, 0x28, 0x30, 0x38, 0x130};
constexpr int N_STR = 6;
constexpr int SOF_LO = 0x100, SOF_HI = 0x400;
constexpr int COUNT_REL = 4, RECORDS_REL = 0x10;
constexpr int PAGE_OFF = 0x08, SLOT_OFF = 0x0C, COSTUME_OFF = 0x10;
constexpr int MAX_SLOT = 24;
static_assert(REC_SIZE == 320 && N_STR == 6 && STR_FIELDS[5] == 0x130);
static_assert(RECORDS_REL == 0x10 && TAIL == 20);

struct TableSpec {
  int rec;
  std::vector<int> strFields;  // 字符串指针字段偏移；空但 hasPool=true 表示需探测
  bool hasPool;
  bool fieldsKnown;  // strFields 是官方定义（true）还是需要探测（false）
  // 仅 messageInfo.bin.xfbin 为 true：官方 ConvertToFile 把记录区整块清零，
  // 0x08/0x10/0x18 之后的 4 字节（0x0C/0x14/0x1C）是 padding 恒为 0，
  // 0x24/0x25 = 0xFF。其他表字段布局不同，绝不能套用。
  bool clearPadAfterString = false;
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
      // 以下 6 张表原为 fieldsKnown=false 靠 detectStringFields 统计探测，
      // 但真实字段出现率差异极大（skillCustomizeParam 从 94% 到 5% 共 13 个
      // 字段），任何单一阈值都会漏掉低频字段 -> 重建后这些字段指针悬空 ->
      // 游戏读技能/图标数据越界黑屏。现按官方好产物逐字节反推硬编码全部字段。
      // 字段 = 记录的 4 字节偏移；判据 = 指向池内可打印 NUL 结尾串。
      {"skillCustomizeParam.xfbin", {0x1C8, {0x48, 0x58, 0x68, 0x78, 0x88, 0x98, 0xA8, 0xC8, 0xD8, 0x168, 0x188, 0x198, 0x1B8}, true, true}},
      {"spSkillCustomizeParam.xfbin", {0x070, {0x30, 0x40, 0x50}, true, true}},
      {"skillIndexSettingParam.xfbin", {0x00C, {}, false, true}},
      {"supportActionParam.xfbin", {0x018, {}, false, true}},
      {"supportSkillRecoverySpeedParam.xfbin", {0x024, {}, false, true}},
      {"spTypeSupportParam.xfbin", {0x0B0, {0x60, 0x88}, true, true}},
      {"playerDoubleEffectParam.xfbin", {0x078, {0x08, 0x20, 0x28}, true, true}},
      {"player_icon.xfbin", {0x028, {0x08, 0x10, 0x18, 0x20}, true, true}},
      {"awakeAura.xfbin", {0x048, {0x00, 0x10, 0x18, 0x28}, true, true}},
      // messageInfo 是 NUCC 1001 表：48 字节记录，3 个 int32 相对指针，
      // +4 是 padding（官方 ConvertToFile 整块清零后从不写）；0x24/0x25=0xFF。
      {"messageInfo.bin.xfbin", {0x030, {0x08, 0x10, 0x18}, true, true, true}},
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
      "awakeAura.xfbin",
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

/// characode 统一键：8 字节记录截到第一个 NUL 再去空白。
/// 官方按完整码比较（8tnr_lx 是 7 字符 + NUL）；旧代码 left(4)/mid(...,4)
/// 会把 8tnr_lx 当成 8tnr，导致 DLC 角色被误判为「基表已有」而不追加。
QByteArray normalizedCode(const QByteArray& raw)
{
  QByteArray k = raw.left(8);
  const int z = k.indexOf('\0');
  if (z >= 0) k.truncate(z);
  return k.trimmed();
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
    // 阈值 0.9 会把「部分记录才有值」的真实字符串字段漏掉（如
    // skillCustomizeParam 的 0x78/0x168/0x198 命中率 74~79%、player_icon
    // 的 0x10/0x20 命中率 47%）。漏掉后 rebuildTable 只重建探测到的字段，
    // 其余字段的指针保持旧值却指向新紧凑池 -> 游戏读技能数据越界 -> 黑屏。
    // 实测：真实字段命中率 >=47%，非字段噪声 <=25%，0.4 可干净分开。
    if (hit >= count * 0.4) out.push_back(fo);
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

// ---- ConvertToFile 式整表重建 -------------------------------------------
// 旧实现把碎片字节追加到原池尾部、只给旧指针加 delta；引擎不认这种布局并黑屏。
// 官方管理器是「反序列化 -> 对象合并 -> 整表重建」：按记录顺序重排紧凑字符串池，
// 逐字段重算 6 个相对指针，回填 count / 两个 3 字节 BE 长度字段，保留 trailer。
//
// 离线实证（tests/golden/characterSelectParam.*）：重建输出与 21:24 官方好产物
// 逐字节相同，除 4 个官方写入的「不透明校验字」（头部 sof-0x20/-0x14/-0x8 与
// trailer+9 处 0x79xxxx）。这些字与原版基表不同却能正常进标题，属于加载器私有
// 元数据，golden test 对它们做归一化后要求全字节相等。
struct Rec {
  QByteArray raw;
  // 动态长度：skillCustomizeParam 有 13 个字符串字段，超过旧的 N_STR=6 上限。
  // 固定数组会截断低频字段 -> 重建后指针悬空 -> 黑屏。
  std::vector<QByteArray> str;
};

bool deserializeRecords(const QByteArray& d, int sof, int n, int rec,
                        const std::vector<int>& sfields, int poolEnd,
                        std::vector<Rec>* out, QString* err)
{
  const qint64 poolStart = static_cast<qint64>(sof) + RECORDS_REL +
                           static_cast<qint64>(n) * rec;
  if (poolStart < 0 || poolStart > poolEnd || poolEnd > d.size()) {
    if (err) *err = "deserialize: pool boundary OOB";
    return false;
  }
  out->clear();
  out->reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    const int e = sof + RECORDS_REL + i * rec;
    if (e < 0 || e + rec > d.size()) {
      if (err) *err = "deserialize: record OOB";
      return false;
    }
    Rec r;
    r.raw = d.mid(e, rec);
    r.str.resize(sfields.size());
    for (size_t k = 0; k < sfields.size(); ++k) {
      const int fo = sfields[k];
      if (fo < 0 || fo + 4 > rec) continue;
      const quint32 off = le32(r.raw, fo);
      if (!off) continue;
      const qint64 t = static_cast<qint64>(e) + fo + off;
      if (t < poolStart || t >= d.size()) {
        if (err) *err = "deserialize: string pointer outside pool";
        return false;
      }
      int z = static_cast<int>(t);
      while (z < d.size() && d.at(z) != 0) ++z;
      if (z >= d.size()) {
        if (err) *err = "deserialize: unterminated string";
        return false;
      }
      r.str[k] = d.mid(static_cast<int>(t), z - static_cast<int>(t));
    }
    out->push_back(std::move(r));
  }
  return true;
}

bool rebuildTable(const QByteArray& base, const QByteArray& frag,
                  const TableSpec& spec, int suffixField,
                  QByteArray* out, int* added, QString* err,
                  bool replace = false, int keyField = -1, qint32 keyValue = 0,
                  const QMap<QByteArray, QByteArray>* suffixMap = nullptr)
{
  int bver = 0, bn = 0, fver = 0, fn = 0;
  const int bsof = locateSof(base, &bver, &bn);
  const int fsof = locateSof(frag, &fver, &fn);
  if (bsof < 0 || fsof < 0 || bsof < SOF_LO || bsof >= SOF_HI) {
    if (err) *err = "locate failed";
    return false;
  }
  const int rec = spec.rec;
  // 所有官方表（包括无字符串池的纯数值表）末尾都有 20 字节固定 trailer。
  // 之前 hasPool=false 时按 0 处理，重建后文件短 20 字节 -> 引擎读越界崩溃。
  const int tailLen = TAIL;
  const int bPoolEnd = base.size() - tailLen;
  const int fPoolEnd = frag.size() - tailLen;
  std::vector<int> sfields = spec.fieldsKnown ? spec.strFields
                                             : detectStringFields(base, bsof, bn, rec);
  std::sort(sfields.begin(), sfields.end());
  // 纯数值表（costumeBreakColorParam / skillIndexSettingParam /
  // supportActionParam / supportSkillRecoverySpeedParam）本来就没有字符串
  // 字段：空字段集是合法定义，不能当成探测失败。仍要做整表重建，否则
  // 这些表的新记录不会被并进去，与官方编译产物不一致。
  if (sfields.empty() && !spec.fieldsKnown) {
    if (err) *err = "no string fields resolved";
    return false;
  }

  std::vector<Rec> baseRecs, fragRecs;
  if (!deserializeRecords(base, bsof, bn, rec, sfields, bPoolEnd, &baseRecs, err) ||
      !deserializeRecords(frag, fsof, fn, rec, sfields, fPoolEnd, &fragRecs, err)) {
    return false;
  }
  // 官方 NSC 管理器给新角色的 CSP/PSP code 加 _000001 后缀。
  // 传入 suffixMap 时按官方 TitleViewModel.cs:1917-1928 的冲突递增结果改写
  // （同一映射同时用于 PSP_code 与 CSP_code）；未传入则维持原 _000001 行为，
  // 保证 golden 包装函数 rebuildTableFile 的结果不变。
  if (suffixField >= 0) {
    for (size_t k = 0; k < sfields.size(); ++k) {
      if (sfields[k] != suffixField) continue;
      for (Rec& r : fragRecs) {
        if (r.str[k].isEmpty()) continue;
        if (suffixMap) {
          const auto it = suffixMap->constFind(r.str[k]);
          if (it != suffixMap->constEnd()) r.str[k] = it.value();
          // 官方 csp_code_replace.ContainsKey 才改名；无键则保持原样。
        } else {
          r.str[k].append("_000001");
        }
      }
    }
  }

  std::vector<Rec> merged = baseRecs;
  // 官方 replace_character 分支：先按关联键删掉基表中该角色的旧记录，
  // 再把 mod 的记录插进去。此前我们不分 ADD/replace 一律追加，导致
  // playerSettingParam / 技能表出现同角色多条记录 -> 战斗初始化崩溃。
  if (replace && keyField >= 0) {
    const auto sameKey = [&](const Rec& r) {
      return static_cast<qint32>(le32(r.raw, keyField)) == keyValue;
    };
    merged.erase(std::remove_if(merged.begin(), merged.end(), sameKey), merged.end());
  }
  merged.insert(merged.end(), fragRecs.begin(), fragRecs.end());
  const int newN = static_cast<int>(merged.size());
  const int newEntries = bsof + RECORDS_REL;
  const qint64 newPoolStart64 = static_cast<qint64>(newEntries) +
                                static_cast<qint64>(newN) * rec;
  if (newPoolStart64 < 0 || newPoolStart64 > INT32_MAX) {
    if (err) *err = "merged table too large";
    return false;
  }
  const int newPoolStart = static_cast<int>(newPoolStart64);

  // 每条记录按字段序拼接自己的字符串，单个 NUL 结尾（紧凑池，无 8 字节填充）。
  QByteArray pool;
  std::vector<std::vector<qint64>> rel(newN, std::vector<qint64>(sfields.size(), -1));
  for (int i = 0; i < newN; ++i) {
    const Rec& r = merged[static_cast<size_t>(i)];
    for (size_t k = 0; k < sfields.size(); ++k) {
      if (r.str[k].isEmpty()) continue;
      rel[static_cast<size_t>(i)][k] = pool.size();
      pool.append(r.str[k]);
      pool.append('\0');
    }
  }

  QByteArray result;
  result.reserve(newPoolStart + pool.size() + tailLen);
  result.append(base.left(newEntries));
  for (int i = 0; i < newN; ++i) {
    QByteArray e = merged[static_cast<size_t>(i)].raw;
    const int recordAddr = newEntries + i * rec;
    for (size_t k = 0; k < sfields.size(); ++k) {
      // 官方 ConvertToFile 先把整块记录区清零，只在字符串非空时写指针：
      // 空字符串字段的指针必须为 0。此处若直接 continue，会沿用源表旧指针，
      // 而字符串池已整体重建 -> 旧指针悬空；多次合并后指向池外，游戏读文本
      // 越界挂起（15 语言 messageInfo 全部损坏）。sfields[k]+4<=rec 已由
      // deserializeRecords 的字段校验保证，写 0 不会越界。
      if (rel[static_cast<size_t>(i)][k] < 0) {
        putLE32(e, sfields[k], 0);
      } else {
        const qint64 f = static_cast<qint64>(newPoolStart) + rel[static_cast<size_t>(i)][k]
                       - (static_cast<qint64>(recordAddr) + sfields[k]);
        if (f < 0 || f > UINT32_MAX) {
          if (err) *err = "rebuilt pointer overflow";
          return false;
        }
        putLE32(e, sfields[k], static_cast<quint32>(f));
      }
      // messageInfo 专属：指针后 4 字节是 padding，官方从不写入，恒为 0。
      if (spec.clearPadAfterString && sfields[k] + 8 <= rec)
        putLE32(e, sfields[k] + 4, 0);
    }
    if (spec.clearPadAfterString && rec >= 0x26) {
      e[0x24] = static_cast<char>(0xFF);
      e[0x25] = static_cast<char>(0xFF);
    }
    result.append(e);
  }
  result.append(pool);
  if (tailLen) result.append(base.right(tailLen));
  putLE32(result, bsof + COUNT_REL, static_cast<quint32>(newN));

  // 两个 3 字节大端长度字段 = sof-0x10 / sof-0x4，增量 = 文件长度差。
  const int oldPoolLen = bPoolEnd - (bsof + RECORDS_REL + bn * rec);
  const qint64 dlen64 = static_cast<qint64>(pool.size()) - oldPoolLen +
                        static_cast<qint64>(newN - bn) * rec;
  if (dlen64 > static_cast<qint64>(0xFFFFFF) || dlen64 < -static_cast<qint64>(0xFFFFFF)) {
    if (err) *err = "size field delta overflow";
    return false;
  }
  const qint32 dlen = static_cast<qint32>(dlen64);
  for (int o : {bsof - 0x10, bsof - 0x04}) {
    if (o < 4 || o + 4 > result.size()) continue;
    const quint32 v = be32(result, o);
    const qint64 nv64 = static_cast<qint64>(v & 0x00FFFFFFu) + dlen;
    if (nv64 < 0 || nv64 > 0xFFFFFF) {
      if (err) *err = "3-byte size field underflow";
      return false;
    }
    putBE32(result, o, (v & 0xFF000000u) | static_cast<quint32>(nv64));
  }
  *out = std::move(result);
  // 统一用「最终记录数 - 基表记录数」表达净增量；replace 分支可能为 0 或负数。
  *added = newN - bn;
  return true;
}

int mergeTable(const QString& path, const QString& fragPath, const QString& outPath,
               QString* err, int suffixField = -1,
               bool replace = false, int keyField = -1, qint32 keyValue = 0,
               const QMap<QByteArray, QByteArray>* suffixMap = nullptr)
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
  QByteArray out;
  int added = 0;
  if (!rebuildTable(base, frag, it->second, suffixField, &out, &added, err,
                    replace, keyField, keyValue, suffixMap)) return -1;
  QFile fo(outPath);
  if (!fo.open(QIODevice::WriteOnly)) { *err = "write failed: " + outPath; return -1; }
  fo.write(out);
  // replace 分支删旧记录后净增量可能为负；这是成功结果，不能当错误返回。
  return qMax(0, added);
}

/// mod 的 messageInfo 碎片里，字符串指针不是相对本记录字段的偏移，
/// 而是相对作者那张完整表的池基准。实测基准 = 碎片池起点 - 最小指针值，
/// 例如 Naruto 碎片 min=0x173、池起点=0x3fc -> 基准 0x289。
/// 这里把每个指针改写成 rebuildTable 需要的「相对本字段」偏移。
static bool normalizeMessageFragment(const QByteArray& in, QByteArray* out, QString* err)
{
  int ver = 0, n = 0;
  const int sof = locateSof(in, &ver, &n);
  if (sof < 0 || n <= 0) { *err = "message sof/count failed"; return false; }
  const int rec = 0x30;
  const int poolStart = sof + 0x10 + n * rec;
  if (poolStart > in.size() - TAIL) { *err = "message pool OOB"; return false; }

  quint64 minPtr = ULLONG_MAX;
  for (int i = 0; i < n; ++i) {
    const int e = sof + 0x10 + i * rec;
    for (int fo : {8, 16, 24}) {
      const quint64 v = static_cast<quint64>(le32(in, e + fo));
      if (v && v < minPtr) minPtr = v;
    }
  }
  if (minPtr == ULLONG_MAX) { *err = "message no pointers"; return false; }
  const qint64 base = static_cast<qint64>(poolStart) - static_cast<qint64>(minPtr);

  QByteArray b = in;
  for (int i = 0; i < n; ++i) {
    const int e = sof + 0x10 + i * rec;
    for (int fo : {8, 16, 24}) {
      const quint64 v = static_cast<quint64>(le32(b, e + fo));
      if (!v) continue;
      const qint64 abs = base + static_cast<qint64>(v);
      if (abs < 0 || abs >= b.size() - TAIL) {
        putLE32(b, e + fo, 0);
        putLE32(b, e + fo + 4, 0);
        continue;
      }
      const qint64 rel = abs - (static_cast<qint64>(e) + fo);
      if (rel < 0 || rel > UINT32_MAX) {
        putLE32(b, e + fo, 0);
        putLE32(b, e + fo + 4, 0);
      } else {
        putLE32(b, e + fo, static_cast<quint32>(rel));
        putLE32(b, e + fo + 4, 0);
      }
    }
  }
  *out = std::move(b);
  return true;
}

/// 把一个 mod 的 messageInfo 碎片并入当前语言表。返回净增记录数。
static int mergeMessageFile(const QString& basePath, const QString& fragPath,
                            const QString& outPath, QString* err)
{
  QByteArray frag;
  { QFile f(fragPath); if (!f.open(QIODevice::ReadOnly)) { *err = "message frag open failed"; return -1; } frag = f.readAll(); }
  // 【4.6.4 文本错根因】碎片 messageInfo 的字符串指针本来就是「相对本记录字段」
  // 偏移（官方 OpenFile: le32(ptr+fo)+ptr+fo；ConvertToFile: poolPos-0x30*x-fo），
  // 与基表同编码。旧版 normalizeMessageFragment() 误把它当「相对池基准」重定，
  // 使 deserialize 出的字符串整体前移若干字节（Power Arc→ower Arc、
  // Here we go! Kurama!→e we go! Kurama!），再写回时指针错位 -> 文本错乱。
  // Python 参考（analysis/rebuild_message_ref.py）已证明：不归一化直接并入，
  // 输出与 NSC 2.0.1.1 黄金产物的 records+pool 区逐字节一致（仅 4 个加载器
  // 忽略的不透明校验字不同）。故此处直接把 frag 交给 rebuildTable。
  const auto it = specs().find(QStringLiteral("messageInfo.bin.xfbin"));
  if (it == specs().end()) { *err = "no message spec"; return -1; }
  QByteArray base;
  { QFile f(basePath); if (!f.open(QIODevice::ReadOnly)) { *err = "message base open failed"; return -1; } base = f.readAll(); }
  QByteArray out;
  int added = 0;
  if (!rebuildTable(base, frag, it->second, -1, &out, &added, err)) return -1;
  QFile o(outPath);
  if (!o.open(QIODevice::WriteOnly)) { *err = "message write failed"; return -1; }
  o.write(out);
  return added;
}

int rebuildTableFileImpl(const QString& basePath, const QString& fragPath,
                         const QString& outPath, QString* err)
{
  return mergeTable(basePath, fragPath, outPath, err, -1);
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

  // 已存在则跳过。characode 每条记录 8 字节，最多 7 字符 + 1 个 NUL。
  // DLC 角色码可能是 7 字符（如 8tnr_lx），绝不能截成 4 字节 —— 否则引擎
  // 按 8tnr 找不到建模，选人界面只剩描边。官方就是原样写 7 字符。
  QSet<QByteArray> exist;
  for (int i = 0; i < n; ++i) {
    const QByteArray rec = b.mid(e + i * 8, 8);
    exist.insert(QByteArray(rec.split('\0').first()));  // 去尾部 NUL 后比较
  }
  QByteArray key(code.toUtf8());
  if (key.size() > 7) key = key.left(7);   // 8 字节记录留 1 个 NUL
  if (exist.contains(key)) {
    QFile o(outPath);
    if (o.open(QIODevice::WriteOnly)) o.write(b);
    return true;
  }
  while (key.size() < 8) key.append('\0');

  QByteArray out = b;
  // 记录就是 8 字节的 key（含尾部 NUL），不能再补 —— 官方 8tnr_lx 就是 8 字节。
  out.insert(end, key);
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

bool mergeCharacodeFileImpl(const QString& basePath, const QString& code,
                            const QString& outPath, QString* err)
{
  return mergeCharacode(basePath, code, outPath, err);
}

/// 官方 CharacterSelectParamViewModel.FreeSlotOnPage 语义：
/// 只有 CostumeIndex==0 的记录占一个选人格；同角色的服装记录
/// CostumeIndex=1..n 与主角共享 page/slot。基表实测 355 条记录里
/// 164 条 costume0、191 条服装，page 0..7、slot 1..24。
/// 旧实现数所有记录且按 1..24 分配 slot+i，导致 3 个形态占 3 个格子。
bool findFreeSelectSlot(const QSet<QPair<int, int>>& used, int& page, int& slot)
{
  // 官方把新角色追加到「最后一页」的空位（golden: page7/slot14），
  // 不是从第 0 页开始捡漏。
  int firstPage = 0;
  for (const auto& p : used) firstPage = qMax(firstPage, p.first);
  for (int pg = firstPage; pg <= 7; ++pg) {
    for (int sl = 1; sl <= MAX_SLOT; ++sl) {
      if (!used.contains(qMakePair(pg, sl))) {
        page = pg;
        slot = sl;
        return true;
      }
    }
  }
  return false;
}

/// 从选人表找一个空位；page[0,7]、slot[1,24]，只数 CostumeIndex==0。
bool nextSelectSlotImpl(const QString& tablePath, int& page, int& slot)
{
  QFile f(tablePath);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray b = f.readAll();
  int n = 0;
  const int sof = locateSof(b, nullptr, &n);
  if (sof < 0) return false;
  const int ent = sof + RECORDS_REL;
  if (ent < 0 || static_cast<qint64>(ent) + static_cast<qint64>(n) * REC_SIZE > b.size()) {
    return false;
  }
  QSet<QPair<int, int>> used;
  for (int i = 0; i < n; ++i) {
    const int e = ent + i * REC_SIZE;
    if (static_cast<int>(le32(b, e + COSTUME_OFF)) != 0) continue;
    used.insert(qMakePair(static_cast<int>(le32(b, e + PAGE_OFF)),
                          static_cast<int>(le32(b, e + SLOT_OFF))));
  }
  return findFreeSelectSlot(used, page, slot);
}

/// 读记录里某个相对指针指向的短字符串（CSP_code 等）。
QByteArray recordString(const QByteArray& b, int recordAddr, int fieldOff, int recordSize)
{
  if (fieldOff < 0 || fieldOff + 4 > recordSize) return QByteArray();
  const quint32 off = le32(b, recordAddr + fieldOff);
  if (!off) return QByteArray();
  const qint64 at = static_cast<qint64>(recordAddr) + fieldOff + off;
  if (at < 0 || at >= b.size()) return QByteArray();
  return stringAt(b, static_cast<int>(at));
}

/// 官方 TitleViewModel：服装模组的 player_icon.CostumeID = costume_index。
/// 只改本次从碎片并入的那几条记录，不动基表原有图标。
void patchIconCostumeId(const QString& tablePath, int first, int last, int costumeIndex,
                        QStringList* errors)
{
  if (first < 0 || last <= first || costumeIndex < 0) return;
  QFile f(tablePath);
  if (!f.open(QIODevice::ReadWrite)) {
    if (errors) errors->append(QStringLiteral("player_icon open failed: ") + tablePath);
    return;
  }
  QByteArray d = f.readAll();
  int n = 0;
  const int sof = locateSof(d, nullptr, &n);
  if (sof < 0 || last > n) {
    f.close();
    if (errors) errors->append(QStringLiteral("player_icon count OOB"));
    return;
  }
  const int ent = sof + RECORDS_REL;
  constexpr int ICON_REC = 0x28;
  constexpr int COSTUME_ID_OFF = 0x04;
  for (int i = first; i < last; ++i) {
    const int e = ent + i * ICON_REC;
    if (e + ICON_REC > d.size()) break;
    putLE32(d, e + COSTUME_ID_OFF, static_cast<quint32>(costumeIndex));
  }
  f.seek(0);
  f.write(d);
  f.close();
}

/// 碎片 characterSelectParam 第一条记录的 CostumeIndex；不存在返回 -1。
int fragCostumeIndex(const QString& fragRoot)
{
  const QString p = fragRoot + QStringLiteral("/ui/max/select/characterSelectParam.xfbin");
  QFile f(p);
  if (!f.open(QIODevice::ReadOnly)) return -1;
  const QByteArray b = f.readAll();
  int n = 0;
  const int sof = locateSof(b, nullptr, &n);
  if (sof < 0 || n <= 0) return -1;
  return static_cast<int>(le32(b, sof + RECORDS_REL + COSTUME_OFF));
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
          if (normalizedCode(bc.mid(sof + 8 + i * 8, 8)) == normalizedCode(raw)) {
            found = true;
            break;
          }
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
    for (int i = 0; i < n; ++i)
      baseCodes.insert(normalizedCode(b.mid(sof + 8 + i * 8, 8)));
    const int h2 = static_cast<int>(be32(q, 0x10));
    const int sof2 = 0x34 + h2;
    const int n2 = static_cast<int>(le32(q, sof2 + 4));
    for (int i = 0; i < n2; ++i) {
      const QByteArray raw = normalizedCode(q.mid(sof2 + 8 + i * 8, 8));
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

/// 读取 MO2 modlist 里启用（'+'）的模组名。
/// 注意：这是【散铺】用的开关（nsc_prepare），不是【编译】开关。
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

/// 解析一个 mod_config.ini 的 [ModManager] EnableMod。
/// 复刻 NSC 2.0.1.1 ViewModel_TitleViewModel.cs:1230-1253 的唯一编译开关：
/// 只有 EnableMod=true 的模组才进编译。手写解析而非 QSettings，避免
/// QSettings 对大小写/注释/无 section 的语义差异。
bool modConfigEnabled(const QString& iniPath)
{
  QFile f(iniPath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  bool inSection = false;
  const QList<QByteArray> lines = f.readAll().split('\n');
  for (const QByteArray& raw : lines) {
    const QByteArray line = raw.trimmed();
    if (line.isEmpty() || line.startsWith('#') || line.startsWith(';')) continue;
    if (line.startsWith('[') && line.endsWith(']')) {
      inSection = line.mid(1, line.size() - 2).trimmed()
                      .compare("ModManager", Qt::CaseInsensitive) == 0;
      continue;
    }
    if (!inSection) continue;
    const int eq = line.indexOf('=');
    if (eq < 0) continue;
    if (line.left(eq).trimmed().compare("EnableMod", Qt::CaseInsensitive) == 0) {
      const QByteArray v = line.mid(eq + 1).trimmed().toLower();
      return v == "true" || v == "1" || v == "yes";
    }
  }
  return false;
}

/// 【编译开关】扫描 <basePath>/mods/ 下所有 mod_config.ini，返回
/// EnableMod=true 的模组根目录（= ini 所在目录）。
/// 与 NSC 2.0.1.1 完全一致：不读 MO2 modlist。九尾鸣人嵌了一层子目录
/// （mods/九尾鸣人/子目录/mod_config.ini），故递归到任意深度；对同一模组
/// 可能出现的多个 ini 去重。返回绝对路径，compile 循环直接用它定位碎片。
QStringList nscEnabledMods(const QString& basePath)
{
  QStringList out;
  const QString modsRoot = basePath + QStringLiteral("/mods");
  QDirIterator it(modsRoot, QStringList{QStringLiteral("mod_config.ini")},
                  QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString ini = it.next();
    if (!modConfigEnabled(ini)) continue;
    const QString md = QFileInfo(ini).absolutePath();
    if (!out.contains(md)) out.append(md);
  }
  out.sort();
  return out;
}

/// 【编译判据】与 NscCompiler.exe 完全一致：ADD 类 NSC 模组的身份标记 =
/// 模组根的 nsc_mod.json 里 "kind":"add" 且 "needsCpk":true；同时必须有
/// character_config.ini / model_config.ini（新忍者注册数据）。
/// 旧判据（Resources/Characters 下有 moddingapi 文件夹）已废弃：实测纲手、
/// 佩恩等 ADD 不带该文件夹但仍参与 NSC 原生编译，用旧判据会漏编。
/// 判据 = MO2 modlist 启用 且 有该标记。非 ADD（散铺替换类、时装模型类）
/// 一律不进编译，只由 VFS 散铺 layer 处理。
QStringList addTypeMods(const QString& basePath, const QString& profile)
{
  QStringList out;
  for (const QString& name : enabledMods(basePath, profile)) {
    const QString md = basePath + QStringLiteral("/mods/") + name;
    if (!QFileInfo(md).isDir()) continue;

    // 主判据：nsc_mod.json kind=add && needsCpk=true（浅层，模组根）。
    bool isAdd = false;
    QFile meta(md + QStringLiteral("/nsc_mod.json"));
    if (meta.open(QIODevice::ReadOnly)) {
      const QByteArray j = meta.readAll();
      const bool kindAdd = j.contains("\"kind\"") &&
          QByteArray(j).replace(' ', "").contains("\"kind\":\"add\"");
      const bool needsCpk = j.contains("\"needsCpk\"") &&
          QByteArray(j).replace(' ', "").contains("\"needsCpk\":true");
      isAdd = kindAdd && needsCpk;
    }
    // 必须有新忍者注册数据；纯散铺模组即便误标 add 也不参与编译。
    // 注意：注册 ini 不在模组根，而在 Characters/<id>/ 或 Models/<id>/ 深层，
    // 必须递归查找（实测 5 个 ADD 全在深层，浅层判据导致 adds=0 编译全空）。
    if (isAdd) {
      bool hasCfg = false;
      QDirIterator cit(md,
                       QStringList{QStringLiteral("character_config.ini"),
                                   QStringLiteral("model_config.ini")},
                       QDir::Files, QDirIterator::Subdirectories);
      while (cit.hasNext()) { hasCfg = true; break; }
      if (!hasCfg) isAdd = false;
    }
    // 兼容旧模组：没有 nsc_mod.json 但带 moddingapi 文件夹 + 注册数据的，仍视为 ADD。
    if (!isAdd && !QFileInfo::exists(md + QStringLiteral("/nsc_mod.json"))) {
      for (const QString& top : {QStringLiteral("Resources"),
                                 QStringLiteral("Characters")}) {
        QDirIterator it(md + QLatin1Char('/') + top,
                        QStringList{QStringLiteral("moddingapi")},
                        QDir::Dirs | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        if (it.hasNext()) { isAdd = true; break; }
      }
    }
    if (isAdd && !out.contains(md)) out.append(md);
  }
  out.sort();
  return out;
}

/// 找模组的参数碎片根（data/ 或 data.nsc_shadowed/，内含
/// spc/playerSettingParam.bin.xfbin）。递归到任意深度：九尾鸣人的碎片在
/// mods/九尾鸣人/子目录/Characters/9nrq/data/ 嵌了两层，旧版只扫一层漏掉。
QString fragRootOf(const QString& modDir)
{
  QDirIterator it(modDir,
                  QStringList{QStringLiteral("playerSettingParam.bin.xfbin")},
                  QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString p = it.next();
    const QString spc = QFileInfo(p).absolutePath();       // .../data/spc
    const QString dataDir = QFileInfo(spc).absolutePath(); // .../data 或 data.nsc_shadowed
    const QString dn = QFileInfo(dataDir).fileName();
    if (dn.compare(QStringLiteral("data"), Qt::CaseInsensitive) == 0 ||
        dn.startsWith(QStringLiteral("data.nsc_shadowed"), Qt::CaseInsensitive)) {
      return dataDir;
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
  // 等待 <stage>.cpk 出现且「大小连续两次采样不变」——272 MB 资源 CPK 写盘
  // 需要时间；只睡 200ms 会在 YACpkTool 还没写完时就把半成品复制走，
  // 结果 staging 里只剩 .info、没有 cpk 本体。
  qint64 lastSize = -1;
  for (int i = 0; i < 720; ++i) {
    const qint64 sz = QFileInfo::exists(generated) ? QFileInfo(generated).size() : 0;
    if (sz > 0 && sz == lastSize) break;
    lastSize = sz;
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

// ---------------------------------------------------------------------------
// 2.0.1.1 gfx 编译链（TitleViewModel.cs:4083-4223）原生复刻。
// 全部只生成 QByteArray / 由调用方写盘，绝不修改 toolchain 基表。

static void appendU8(QByteArray* out, quint8 v)
{
  out->append(static_cast<char>(v));
}

static void appendU16LE(QByteArray* out, quint16 v)
{
  const char p[2] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF)};
  out->append(p, 2);
}

static void appendU32LE(QByteArray* out, quint32 v)
{
  const char p[4] = {static_cast<char>(v & 0xFF),
                     static_cast<char>((v >> 8) & 0xFF),
                     static_cast<char>((v >> 16) & 0xFF),
                     static_cast<char>((v >> 24) & 0xFF)};
  out->append(p, 4);
}

static void putU16LE(QByteArray* b, int off, quint16 v)
{
  if (off < 0 || off + 2 > b->size()) return;
  std::memcpy(b->data() + off, &v, 2);
}

/// 基表 player_icon 的全部 BaseIcon(+0x08)，对应源码 1699-1705。
static void collectBasePlayerIconNames(const QString& tablePath, QSet<QByteArray>* out,
                                       QStringList* errors)
{
  const auto it = specs().find(QStringLiteral("player_icon.xfbin"));
  if (it == specs().end()) return;
  QFile f(tablePath);
  if (!f.open(QIODevice::ReadOnly)) {
    if (errors) errors->append(QStringLiteral("player_icon base open failed: ") + tablePath);
    return;
  }
  const QByteArray b = f.readAll();
  const int sof = locateSof(b, nullptr, nullptr);
  const int n = tableCount(tablePath);
  if (sof < 0 || n <= 0) return;
  const int rec = it->second.rec;
  const int ent = sof + 0x10;
  for (int i = 0; i < n; ++i) {
    const QByteArray s = recordString(b, ent + i * rec, 0x08, rec);
    if (!s.isEmpty()) out->insert(s);
  }
}

/// 本次并入的新 player_icon 记录里的 BaseIcon；源码 2484-2486 / 3607-3609。
static void collectNewPlayerIconNames(const QString& tablePath, int first, int last,
                                      const QSet<QByteArray>& baseIcons,
                                      QStringList* iconNames, QStringList* errors)
{
  if (!iconNames || first < 0 || last <= first) return;
  const auto it = specs().find(QStringLiteral("player_icon.xfbin"));
  if (it == specs().end()) return;
  QFile f(tablePath);
  if (!f.open(QIODevice::ReadOnly)) {
    if (errors) errors->append(QStringLiteral("player_icon merged open failed: ") + tablePath);
    return;
  }
  const QByteArray b = f.readAll();
  const int sof = locateSof(b, nullptr, nullptr);
  const int n = tableCount(tablePath);
  if (sof < 0 || n <= 0) return;
  const int rec = it->second.rec;
  const int ent = sof + 0x10;
  const int end = qMin(last, n);
  for (int i = first; i < end; ++i) {
    const QByteArray s = recordString(b, ent + i * rec, 0x08, rec);
    if (s.isEmpty() || baseIcons.contains(s)) continue;
    const QString name = QString::fromUtf8(s);
    if (!iconNames->contains(name)) iconNames->append(name);
  }
}

/// 复制 DefaultIcons 到 cpk_assets stage，并返回去 "_charicon_s" 后缀的图标名。
/// 源码 4131-4143；成功版只有 s_test_charicon_s.xfbin。
static QStringList stageDefaultIcons(const QString& toolchain, const QString& cpkAssetsStage,
                                     QStringList* errors)
{
  QStringList names;
  const QString srcDir = toolchain + QStringLiteral("/DefaultIcons");
  QDir src(srcDir);
  if (!src.exists()) {
    if (errors) errors->append(QStringLiteral("DefaultIcons missing: ") + srcDir);
    return names;
  }
  QStringList files;
  QDirIterator it(srcDir, QStringList{QStringLiteral("*.xfbin")},
                  QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) files.append(it.next());
  std::sort(files.begin(), files.end(), [](const QString& a, const QString& b) {
    return QFileInfo(a).fileName().compare(QFileInfo(b).fileName(), Qt::CaseInsensitive) < 0;
  });
  const QString dstDir = cpkAssetsStage +
      QStringLiteral("/data/ui/flash/OTHER/charicon_s");
  QDir().mkpath(dstDir);
  for (const QString& f : files) {
    const QString fileName = QFileInfo(f).fileName();
    const QString dst = dstDir + QStringLiteral("/") + fileName;
    QFile::remove(dst);
    if (!QFile::copy(f, dst)) {
      if (errors) errors->append(QStringLiteral("DefaultIcons copy failed: ") + fileName);
      continue;
    }
    QString name = QFileInfo(f).completeBaseName();
    name.remove(QStringLiteral("_charicon_s"));
    names.append(name);
  }
  return names;
}

/// 源码 4124-4129：charsel.gfx[0x40950] = 1 + MaxPage(合并后选人表)。
static QByteArray patchedCharselGfx(const QString& toolchain,
                                    const QString& mergedSelectTable,
                                    QStringList* errors)
{
  QFile gf(toolchain + QStringLiteral("/charsel.gfx"));
  if (!gf.open(QIODevice::ReadOnly)) {
    if (errors) errors->append(QStringLiteral("charsel.gfx open failed"));
    return QByteArray();
  }
  QByteArray g = gf.readAll();
  if (g.size() <= 0x40950) {
    if (errors) errors->append(QStringLiteral("charsel.gfx too small for page offset"));
    return QByteArray();
  }
  QFile tf(mergedSelectTable);
  if (!tf.open(QIODevice::ReadOnly)) {
    if (errors) errors->append(QStringLiteral("merged characterSelectParam open failed"));
    return QByteArray();
  }
  const QByteArray t = tf.readAll();
  const int sof = locateSof(t, nullptr, nullptr);
  const int n = tableCount(mergedSelectTable);
  if (sof < 0 || n <= 0) {
    if (errors) errors->append(QStringLiteral("merged characterSelectParam invalid"));
    return QByteArray();
  }
  const int ent = sof + 0x10;
  if (ent < 0 || static_cast<qint64>(ent) + static_cast<qint64>(n) * REC_SIZE > t.size()) {
    if (errors) errors->append(QStringLiteral("merged characterSelectParam OOB"));
    return QByteArray();
  }
  int maxPage = 0;
  for (int i = 0; i < n; ++i) {
    const int e = ent + i * REC_SIZE;
    maxPage = qMax(maxPage, static_cast<int>(le32(t, e + PAGE_OFF)));
  }
  g[0x40950] = static_cast<char>((1 + maxPage) & 0xFF);
  return g;
}

/// 源码 4173-4223：charicon_s.gfx 四段动态生成。
/// 已用游戏根 108924B 产物逐字节回放 MATCH（8tnr -> s_test，n=2）。
static QByteArray patchedChariconGfx(const QString& toolchain,
                                     const QStringList& iconNames,
                                     QStringList* errors)
{
  static const unsigned char kSection[0x47] = {
      0x0C, 0xFC, 0x85, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x80, 0x00, 0xBF, 0x00,
      0x33, 0x00, 0x00, 0x00, 0x86, 0x01, 0x65, 0x80, 0x28, 0x05, 0x80, 0x28, 0x00, 0x02, 0x41, 0xFF,
      0xFF, 0xD9, 0x40, 0x00, 0x05, 0x00, 0x00, 0x00, 0x41, 0x85, 0x01, 0xD9, 0x40, 0x00, 0x05, 0x00,
      0x00, 0x0C, 0xB0, 0x0B, 0x00, 0x00, 0x20, 0x15, 0x96, 0x01, 0x60, 0x17, 0x62, 0x80, 0x3B, 0x54,
      0x01, 0xD9, 0x60, 0x0E, 0xDB, 0x00, 0x00};
  constexpr int kTemplateSize = 0x1A880;
  constexpr int kIconCount = 0x1CE;
  constexpr int kIconCount2 = 0xE3;
  constexpr int kExternalImageCount = 5;

  QFile f(toolchain + QStringLiteral("/charicon_s.gfx"));
  if (!f.open(QIODevice::ReadOnly)) {
    if (errors) errors->append(QStringLiteral("charicon_s.gfx open failed"));
    return QByteArray();
  }
  const QByteArray src = f.readAll();
  if (src.size() < kTemplateSize) {
    if (errors) errors->append(QStringLiteral("charicon_s.gfx template too small"));
    return QByteArray();
  }
  QByteArray header = src.left(0xCB);
  QByteArray body1 = src.mid(0xCB, 0x4580);
  QByteArray body2 = src.mid(0x464B, 0x120A);
  QByteArray end = src.mid(0x5855, 0x1502B);

  static const unsigned char kTag[9] = {0x09, 0x00, 0x0E, 0x00, 0x80, 0x00, 0x80, 0x00, 0x00};
  for (int i = 0; i < iconNames.size(); ++i) {
    QByteArray dds = iconNames.at(i).toLatin1();  // 与 Encoding.ASCII 一致
    dds += QStringLiteral("_charicon_s.dds").toLatin1();
    // header external-image 块（源码 4189-4195）
    appendU8(&header, static_cast<quint8>(0x4C + dds.size()));
    appendU8(&header, 0xFC);
    appendU16LE(&header, static_cast<quint16>(kExternalImageCount + i));
    header.append(reinterpret_cast<const char*>(kTag), sizeof(kTag));
    appendU8(&header, static_cast<quint8>(dds.size()));
    header.append(dds);
    // body1 section（源码 4196-4207）
    QByteArray section(reinterpret_cast<const char*>(kSection), sizeof(kSection));
    putU16LE(&section, 0x02, static_cast<quint16>(kIconCount + i * 2));
    putU16LE(&section, 0x04, static_cast<quint16>(kExternalImageCount + i));
    putU16LE(&section, 0x14, static_cast<quint16>(kIconCount + 1 + i * 2));
    putU16LE(&section, 0x29, static_cast<quint16>(kIconCount + i * 2));
    body1.append(section);
    // body2 name 段（源码 4203-4209）
    const QByteArray name = iconNames.at(i).toLatin1();
    appendU8(&body2, 0xFF);
    appendU8(&body2, 0x0A);
    appendU32LE(&body2, static_cast<quint32>(name.size() + 1));
    body2.append(name);
    static const unsigned char kNameTail[6] = {0x00, 0x85, 0x06, 0x03, 0x01, 0x00};
    body2.append(reinterpret_cast<const char*>(kNameTail), sizeof(kNameTail));
    appendU16LE(&body2, static_cast<quint16>(kIconCount + 1 + i * 2));
    appendU8(&body2, 0x40);
    appendU8(&body2, 0x00);
  }
  const int n = iconNames.size();
  putLE32(body2, 0x02, static_cast<quint32>(body2.size() - 4));             // 4211
  putU16LE(&body2, 0x06, static_cast<quint16>(kIconCount + n * 2));          // 4212
  putU16LE(&body2, 0x08, static_cast<quint16>(kIconCount2 + n));             // 4213
  putU16LE(&end, 0x08, static_cast<quint16>(kIconCount + 1 + n * 2));        // 4214
  putU16LE(&end, 0x15, static_cast<quint16>(kIconCount + n * 2));            // 4215
  putU16LE(&end, 0x7D, static_cast<quint16>(kIconCount + 1 + n * 2));        // 4216
  putU16LE(&end, 0x14F7D, static_cast<quint16>(kIconCount + n * 2));         // 4217

  QByteArray out = header;
  out.append(body1);
  out.append(body2);
  out.append(end);
  putLE32(out, 0x04, static_cast<quint32>(out.size()));                      // 4222
  return out;
}

/// 覆盖游戏根 data/ui/flash/OTHER 前先备份到 <work>/gfx_backup。
static void writeGameRootGfx(const QString& gameRoot, const QString& work,
                             const QString& relative, const QByteArray& data,
                             QStringList* errors)
{
  if (gameRoot.isEmpty()) {
    if (errors) errors->append(QStringLiteral("gameRoot empty; gfx not written: ") + relative);
    return;
  }
  if (data.isEmpty()) return;
  const QString target = gameRoot + QStringLiteral("/") + relative;
  QDir().mkpath(QFileInfo(target).absolutePath());
  if (QFileInfo::exists(target)) {
    static int backupSeq = 0;
    const QString stamp = QDateTime::currentDateTimeUtc()
                              .toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")) +
                          QStringLiteral("_") + QString::number(++backupSeq);
    const QString backupDir = work + QStringLiteral("/gfx_backup");
    QDir().mkpath(backupDir);
    const QString backup = backupDir + QStringLiteral("/") +
                           QFileInfo(target).fileName() + QStringLiteral(".") +
                           stamp + QStringLiteral(".bak");
    if (!QFile::copy(target, backup)) {
      if (errors) errors->append(QStringLiteral("gfx backup failed: ") + target);
      return;  // 备份失败就不覆盖，避免丢失用户产物
    }
  }
  QFile::remove(target);
  QFile out(target);
  if (!out.open(QIODevice::WriteOnly)) {
    if (errors) errors->append(QStringLiteral("gfx write failed: ") + target);
    return;
  }
  if (out.write(data) != data.size()) {
    if (errors) errors->append(QStringLiteral("gfx short write: ") + target);
  }
}

}  // namespace

bool nextSelectSlot(const QString& tablePath, int& page, int& slot)
{
  return nextSelectSlotImpl(tablePath, page, slot);
}

int rebuildTableFile(const QString& basePath, const QString& fragPath,
                     const QString& outPath, QString* err)
{
  return rebuildTableFileImpl(basePath, fragPath, outPath, err);
}

bool mergeCharacodeFile(const QString& basePath, const QString& code,
                        const QString& outPath, QString* err)
{
  return mergeCharacodeFileImpl(basePath, code, outPath, err);
}

int probeStringFieldCount(const QString& tablePath)
{
  QFile f(tablePath);
  if (!f.open(QIODevice::ReadOnly)) return 0;
  const QByteArray d = f.readAll();
  int ver = 0, n = 0;
  const int sof = locateSof(d, &ver, &n);
  if (sof < 0 || n <= 0) return 0;
  const auto it = specs().find(QFileInfo(tablePath).fileName());
  if (it == specs().end()) return 0;
  const TableSpec& spec = it->second;
  if (spec.fieldsKnown) return static_cast<int>(spec.strFields.size());
  return static_cast<int>(detectStringFields(d, sof, n, spec.rec).size());
}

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
  // 【黑屏根因 2026-12-14】原先判据 `cc.size() <= 2580` 把工具链里
  // 2560B / 279 条的 vanilla characode 当成"正确"，而游戏 1.71 与
  // NSC 2.0.1.1 编译产物要求的是 2584B / 280 条（含 9nns）。
  // golden test 用的是 res/official/characode.bin.xfbin（2584B，正确），
  // 编译却走了工具链的 2560B（错误）-> 基表与 golden 不一致 -> 黑屏。
  // 修复：工具链 26 张表已用内嵌正确基表就地替换（备份在 mod-tools/backup/
  // 2026-12-14_toolchain_tables_old）；判据收紧为"必须恰好 2584B"，
  // 若将来工具链被还原成旧表则直接拒绝，避免再次用错基表编译。
  // basePath 是 MO2 实例根（<MO2>/NARUTO X BORUTO）；MO2 根 = 它的父目录。
  const QFileInfo bi(basePath);
  const QString mo2Root = bi.absolutePath();
  const auto rightCharacode = [](const QString& dir) -> bool {
    const QString cc = dir + QStringLiteral("/characode.bin.xfbin");
    // 2584 = NSC 2.0.1.1 / 游戏 1.71 的正确 characode（280 条，含 9nns）。
    // 2560 = 缺 9nns 的 vanilla；<=2580 会把错表放进来。
    return QFileInfo::exists(cc) && QFileInfo(cc).size() == 2584 &&
           QFileInfo(dir + QStringLiteral("/characterSelectParam.xfbin")).isFile();
  };
  const QString selfContained = mo2Root + QStringLiteral("/nsc-toolchain/ParamFiles/NSC");
  if (rightCharacode(selfContained)) return selfContained;
  // 兼容：basePath 本身直接就是 MO2 根的情况
  const QString selfContained2 = basePath + QStringLiteral("/nsc-toolchain/ParamFiles/NSC");
  if (rightCharacode(selfContained2)) return selfContained2;
  // 工具链基表版本不对 -> 返回空，让调用方 releaseBaseTables() 用内嵌的
  // 2584B 正确基表（res/official，与 golden test 同一份）。
  return QString();
}

QString findYacCpkTool(const QString& basePath)
{
  const QString mo2Root = QFileInfo(basePath).absolutePath();
  const QStringList roots = {
      mo2Root + QStringLiteral("/nsc-toolchain/tools"),          // 自包含工具链（首选）
      basePath + QStringLiteral("/nsc-toolchain/tools"),
      mo2Root + QStringLiteral("/mod-tools/toolchain"),
      basePath + QStringLiteral("/mod-tools/toolchain")};
  for (const QString& root : roots) {
    if (!QFileInfo(root).isDir()) continue;
    QDirIterator it(root, QStringList{QStringLiteral("YACpkTool.exe")},
                    QDir::Files, QDirIterator::Subdirectories);
    if (it.hasNext()) return it.next();
  }
  return QString();
}

/// duelPlayerParam 是独立布局（不是标准 NUCC 表）。官方
/// DuelPlayerParamEditorViewModel.ConvertToFile() 是【整表重建】：重拼
/// BinPath/BinName 字符串池、按记录数重建 bin1/section 索引段、回填全部头字段，
/// 并把每条记录的 0x316/0x322 两处字节置 0。之前用"追加记录到文件尾 + 只改
/// 0x24"的简化版，导致 9nrq 模型名索引全乱 -> 选人只有描边/没有建模。
///
/// 本实现已用 Python 参考版逐字节验证：基表(2.0.1.1, 279 记录) + 9nrq 碎片
/// == 用户用 NSC 2.0.1.1 编出的黄金产物（254436B，diff bytes = 0）。
/// 布局（基表实测，可动态探测）：
///   0x00..0x7F 头；0x80 起 BinPath 池(每条一个 D:/.../bin/<code>prm_bas.bin\0)；
///   再一个 NUL 分隔；BinName 池(第0名,Page0,index,其余名)；4 字节对齐；
///   bin1 = 48B 固定 + (n-1)*12B；section = 16B 固定 + (n-1)*16B；
///   40B 固定尾(含两处 0x19->0)；SOF 起 n 条记录(前 n-1 条 808B, 末条 780B
///   内含 20B trailer)。h@0x10 = SOF-68。
static bool mergeDuelPlayerParam(const QString& basePath, const QString& fragPath,
                                 const QString& outPath, QString* err)
{
  QByteArray b, f;
  { QFile in(basePath); if (!in.open(QIODevice::ReadOnly)) { *err = "duel base open failed"; return false; } b = in.readAll(); }
  { QFile in(fragPath); if (!in.open(QIODevice::ReadOnly)) { *err = "duel frag open failed"; return false; } f = in.readAll(); }
  auto be = [](const QByteArray& d, int o) -> quint32 {
    if (o < 0 || o + 4 > d.size()) return 0;
    return (static_cast<quint32>(static_cast<uchar>(d[o])) << 24) |
           (static_cast<quint32>(static_cast<uchar>(d[o+1])) << 16) |
           (static_cast<quint32>(static_cast<uchar>(d[o+2])) << 8) |
           static_cast<quint32>(static_cast<uchar>(d[o+3]));
  };
  auto putBe = [](QByteArray& d, int o, quint32 v) {
    if (o < 0 || o + 4 > d.size()) return;
    const uchar p[4] = {static_cast<uchar>(v >> 24), static_cast<uchar>(v >> 16),
                        static_cast<uchar>(v >> 8), static_cast<uchar>(v)};
    std::memcpy(d.data() + o, p, 4);
  };
  constexpr int STRIDE = 808, DATA = 780;

  // --- 动态探测基表池边界 ---
  const int bSof = 68 + static_cast<int>(be(b, 0x10));
  const int bn = static_cast<int>(be(b, 0x24)) - 1;   // 记录数（不含首空）
  if (bn <= 0 || bSof <= 0 || bSof > b.size()) { *err = "duel base layout OOB"; return false; }
  int bp = 0x80;                                       // BinPath 池起点
  while (bp < bSof) {
    const int e = b.indexOf('\0', bp);
    if (e < 0 || e >= bSof) { *err = "duel binpath pool OOB"; return false; }
    if (!b.mid(bp, e - bp).startsWith("D:/")) break;
    bp = e + 1;
  }
  const int binPathEnd = bp;                           // 指向分隔 NUL
  const int binNameStart = bp + 1;
  int q = binNameStart;
  while (q < bSof) {
    const int e = b.indexOf('\0', q);
    if (e < 0 || e >= bSof) { *err = "duel binname pool OOB"; return false; }
    const QByteArray s = b.mid(q, e - q);
    bool printable = !s.isEmpty();
    for (char c : s) { const uchar u = static_cast<uchar>(c); if (u < 32 || u >= 127) { printable = false; break; } }
    if (!printable) break;
    q = e + 1;
  }
  const int binNameEnd = q;
  const QByteArray tail40 = b.mid(bSof - 40, 40);       // SOF 前 40B 固定尾

  // --- 从碎片提取新增记录的 BinPath / BinName / 780B 记录体 ---
  const int fSof = 68 + static_cast<int>(be(f, 0x10));
  const int fn = static_cast<int>(be(f, 0x24)) - 1;
  if (fn <= 0 || fSof <= 0 || fSof + DATA > f.size()) { *err = "duel frag layout OOB"; return false; }
  int fp = 0x80;
  QByteArray newPath;
  while (fp < fSof) {
    const int e = f.indexOf('\0', fp);
    if (e < 0 || e >= fSof) break;
    const QByteArray s = f.mid(fp, e - fp);
    if (!s.startsWith("D:/")) break;
    newPath = s;
    fp = e + 1;
  }
  // 新名 = BinPath 去掉目录与 .bin 后缀，如 ".../9nrqprm_bas.bin" -> "9nrqprm_bas"
  QByteArray newName = newPath;
  const int slash = newName.lastIndexOf('/');
  if (slash >= 0) newName = newName.mid(slash + 1);
  if (newName.endsWith(".bin")) newName.chop(4);
  if (newPath.isEmpty() || newName.isEmpty()) { *err = "duel frag path/name missing"; return false; }
  const QByteArray newRec = f.mid(fSof, DATA);           // 第一条碎片的 780B 记录

  // --- 整表重建（严格对齐官方 ConvertToFile，已逐字节验证） ---
  const QByteArray FIXED48 = QByteArray(15, '\0') +
      QByteArray::fromHex("010000000100000001000000020000000000000002000000030000000000000003");
  const QByteArray FIXED16 = QByteArray::fromHex("00000000000000010000000200000003");
  auto be32a = [](quint32 v) -> QByteArray {
    return QByteArray(1, static_cast<char>(v >> 24)) + QByteArray(1, static_cast<char>(v >> 16)) +
           QByteArray(1, static_cast<char>(v >> 8)) + QByteArray(1, static_cast<char>(v));
  };
  const int newCnt = bn + 1;                             // 追加 1 条新记录
  QByteArray out;
  out.reserve(b.size() + STRIDE + newPath.size() + newName.size() + 64);
  out += b.left(0x80);                                   // 头
  out += b.mid(0x80, binPathEnd - 0x80);                 // BinPath 池
  out += newPath; out += '\0';                           // + 新 BinPath
  out += '\0';                                           // 分隔 NUL
  out += b.mid(binNameStart, binNameEnd - binNameStart); // BinName 池
  out += newName; out += '\0';                           // + 新 BinName
  while (out.size() % 4) out += '\0';                    // 4 字节对齐
  out += FIXED48;
  for (int x = 1; x < newCnt; ++x) {
    const int ae = x - 1;
    out += QByteArray::fromHex("00000001");
    out += be32a(2 + ae); out += be32a(4 + ae);
  }
  out += FIXED16;
  for (int x = 1; x < newCnt; ++x) {
    const int ae = x - 1;
    out += QByteArray(4, '\0');
    out += be32a(4 + ae);
    out += QByteArray::fromHex("00000002");
    out += QByteArray::fromHex("00000003");
  }
  QByteArray tail = tail40;
  for (int i = 0; i < tail.size(); ++i) if (tail[i] == 0x19) tail[i] = 0; // 官方重建置 0
  out += tail;
  const int newSof = out.size();
  // 旧记录原样保留，仅把 0x316/0x322（相对记录）两处 0x19 置 0
  for (int i = 0; i < bn; ++i) {
    QByteArray rec = b.mid(bSof + i * STRIDE, STRIDE);
    if (rec.size() == STRIDE) {
      rec[790] = 0;  // 官方 ConvertToFile 重建时这两处恒置 0
      rec[802] = 0;
    }
    out += rec;
  }
  // 新记录：28B 记录分隔结构（同 tail 末 28B）+ 780B 记录体（内含 20B trailer）
  out += tail.mid(12);
  out += newRec;
  // 回填头字段（全部实测增量）
  putBe(out, 0x10, static_cast<quint32>(newSof - 68));
  putBe(out, 0x24, static_cast<quint32>(newCnt + 1));
  putBe(out, 0x28, be(b, 0x28) + static_cast<quint32>(newPath.size() + 1));
  putBe(out, 0x2C, be(b, 0x2C) + 1);
  putBe(out, 0x30, be(b, 0x30) + static_cast<quint32>(newName.size() + 1));
  putBe(out, 0x34, be(b, 0x34) + 1);
  putBe(out, 0x38, be(b, 0x38) + static_cast<quint32>(newName.size() + 1));
  putBe(out, 0x3C, be(b, 0x3C) + 4);
  // 0x18 是与角色绑定的标识字段：官方重建时取新增碎片里的值（实测黄金该
  // 字段 == 9nrq 碎片的 0x18，非基表值），必须与模型记录一起更新。
  putBe(out, 0x18, be(f, 0x18));

  QFile o(outPath);
  if (!o.open(QIODevice::WriteOnly)) { *err = "duel write failed"; return false; }
  o.write(out);
  return true;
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
                             QStringList* errors, int* costumeIndex = nullptr)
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
          if (costumeIndex) *costumeIndex = c;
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
          if (costumeIndex && *costumeIndex < 0) *costumeIndex = c;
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

/// 写 8 字节 .cpk.info（DWORD0=priority、DWORD1=1），写后回读校验。
bool writeCpkInfo(const QString& cpkPath, int priority, QString* err)
{
  if (priority < 0 || priority > 255) {
    if (err) *err = "cpk.info priority out of range";
    return false;
  }
  const QString infoPath = cpkPath + QStringLiteral(".info");
  QByteArray bytes(8, '\0');
  bytes[0] = static_cast<char>(static_cast<uchar>(priority));
  bytes[4] = '\1';
  QFile f(infoPath);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(bytes) != 8) {
    if (err) *err = "cpk.info write failed: " + infoPath;
    return false;
  }
  f.close();
  QFile v(infoPath);
  if (!v.open(QIODevice::ReadOnly) || v.readAll() != bytes) {
    if (err) *err = "cpk.info readback mismatch: " + infoPath;
    return false;
  }
  return true;
}

/// 把 staging/base_game 的产物发布到游戏根 moddingapi/mods/base_game。
/// 用户要求：ModdingAPI 产物直接放游戏根，不进 MO2 overwrite 覆盖层。
bool publishStagingToGameRoot(const QString& gameRoot,
                              const QString& stagingRoot, QStringList* errors)
{
  const QString srcDir = stagingRoot + QStringLiteral("/base_game");
  if (gameRoot.isEmpty() || !QFileInfo(srcDir).isDir()) return false;
  const QString dstDir = gameRoot + QStringLiteral("/moddingapi/mods/base_game");
  QDir().mkpath(dstDir);
  int published = 0;
  QDirIterator it(srcDir, QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString src = it.next();
    const QString rel = QDir(srcDir).relativeFilePath(src);
    const QString dst = dstDir + QStringLiteral("/") + rel;
    if (QFileInfo::exists(dst) && QFileInfo(dst).size() == QFileInfo(src).size() &&
        QFileInfo(dst).lastModified() >= QFileInfo(src).lastModified()) {
      continue;
    }
    if (QFile::exists(dst)) QFile::remove(dst);
    if (!QFile::copy(src, dst)) {
      if (errors) errors->append("staging publish failed: " + rel);
      continue;
    }
    ++published;
  }
  return published >= 0;
}

/// 官方 TitleViewModel.cs:1917-1928：对碎片每条 PSP_code 无条件加 "_000001"，
/// 若结果已存在于当前基表（含前序 mod 累加）则递增到 "_000002"...；同时把
/// 旧→新映射记入 csp_code_replace，供 characterSelectParam 的 CSP_code 共用。
/// 官方 PSPCodeExists 是完整串精确匹配（PlayerSettingParamViewModel.cs）。
static QMap<QByteArray, QByteArray> buildPspSuffixMap(const QString& basePath,
                                                      const QString& fragPath)
{
  QMap<QByteArray, QByteArray> map;
  auto readCodes = [](const QString& p) {
    QList<QByteArray> out;
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly)) return out;
    const QByteArray d = f.readAll();
    int n = 0;
    const int sof = locateSof(d, nullptr, &n);
    if (sof < 0) return out;
    const int ent = sof + RECORDS_REL;
    for (int i = 0; i < n; ++i)
      out.append(recordString(d, ent + i * 0x40, 0x10, 0x40));
    return out;
  };
  QSet<QByteArray> baseCodes;
  for (const QByteArray& c : readCodes(basePath))
    if (!c.isEmpty()) baseCodes.insert(c);
  for (const QByteArray& c : readCodes(fragPath)) {
    // 碎片内重复 code 只映射一次（官方 Dictionary.Add 也不允许重复键）。
    if (c.isEmpty() || map.contains(c)) continue;
    int idx = 0;
    QByteArray nw;
    do {
      ++idx;
      nw = c + "_" + QByteArray::number(idx).rightJustified(6, '0');
    } while (baseCodes.contains(nw));
    baseCodes.insert(nw);
    map.insert(c, nw);
  }
  return map;
}

Result compile(const QString& basePath, const QString& profile,
               const QString& stagingRoot, const QString& backupRoot,
               const QString& gameRoot)
{
  Result r;
  r.stagingPath = stagingRoot;
  // 工作目录（先建，用于释放内嵌资源）
  const QString work = backupRoot + QStringLiteral("/nsc_compile");
  QDir().mkpath(work);

  // 基表：优先用当前安装的官方 ParamFiles（与官方管理器完全同一份数据）；
  // 找不到才回退内嵌快照，避免旧 message/基表与当前游戏版本错配。
  QString tc = findToolchain(basePath);
  if (tc.isEmpty()) {
    tc = releaseBaseTables(work);
    r.errors.append("installed ParamFiles unavailable, fell back to embedded snapshot");
  }
  if (tc.isEmpty()) {
    r.errors.append("no base tables available");
    return r;
  }

  // 【编译开关 4.6.4】只有 MO2 启用 且 带 moddingapi 标记的 ADD 类型进编译。
  // 用户判据：Resources/ 或 Characters/ 下有 moddingapi 文件夹 = ADD；
  // 其余 NSC 模组（替换散铺类、时装模型类）一律不编译，只走 VFS 散铺。
  // 实测 Default 配置只启用 Naruto Uzumaki(9nrq) 一个 ADD，与黄金一致。
  const QStringList nscMods = addTypeMods(basePath, profile);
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
  for (const QString& md : nscMods) {
    if (!QFileInfo(md).isDir()) continue;
    const QString name = QFileInfo(md).fileName();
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
  std::map<QString, QString> curMsg;  // 语言 -> 已合并 mod 文本的 messageInfo
  for (const QString& t : mergeTableNames()) {
    const QString src = tc + QStringLiteral("/") + t;
    if (QFileInfo::exists(src)) cur[t] = src;
  }
  int nextId = baseCharCount + 1;
  int seq = 0;
  // player_icon 的本次合并区间：服装模组要按官方语义写 CostumeID(+0x04)，
  // 只改本次并入的记录，不动基表已有图标。
  const QString iconKey = QStringLiteral("player_icon.xfbin");
  // 2.0.1.1 的 BaseIcon 判重用基表已有集合（源码 1699-1705）。
  QSet<QByteArray> basePlayerIcons;
  collectBasePlayerIconNames(tc + QStringLiteral("/") + iconKey, &basePlayerIcons, &r.errors);
  // mod 图标先入列，DefaultIcons 在 mod 循环结束后追加，顺序与官方一致。
  QStringList gfxIconNames;
  int iconBefore = tableCount(cur.count(iconKey) ? cur[iconKey]
                                                 : (tc + QStringLiteral("/") + iconKey));
  int iconAfter = iconBefore;

  for (const AddMod& m : addMods) {
    // ADD 型按序分配新索引；原版加服装用碎片自带的现有 CID
    const int cid = m.code.isAdd ? nextId++ : m.code.cid;
    // 官方 csp_code_replace：PSP_code 旧→新映射，PSP 与 CSP 两张表共用。
    QMap<QByteArray, QByteArray> pspSuffixMap;
    // 官方 RemovedCSPCodes：replace 时被删 PSP 记录的旧 PSP_code，
    // 供 characterSelectParam 找回原 page/slot。
    QSet<QByteArray> removedCodes;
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
        // 官方 2.0.1.1 TitleViewModel.cs:1917-1928：碎片 PSP_code 无条件加
        // _000001，与当前基表完整串冲突则递增；映射供 characterSelectParam
        // 的 CSP_code 共用。不再用「基表已有就跳过整表」的早退逻辑。
        pspSuffixMap = buildPspSuffixMap(cur[t], fp);
        // 官方 TitleViewModel.cs:1942-1951：replace 时先记下被删旧记录的
        // PSP_code（RemovedCSPCodes），供 characterSelectParam 找回旧槽位。
        if (!m.code.isAdd) {
          QFile bf(cur[t]);
          if (bf.open(QIODevice::ReadOnly)) {
            const QByteArray bd = bf.readAll();
            const int bs = locateSof(bd, nullptr, nullptr);
            if (bs >= 0) {
              const int bent = bs + 0x10;
              for (int i = 0; i < before; ++i) {
                const int be = bent + i * 0x40;
                if (static_cast<qint32>(le32(bd, be + 0x04)) != cid) continue;
                const QByteArray code = recordString(bd, be, 0x10, 0x40);
                if (!code.isEmpty()) removedCodes.insert(code);
              }
            }
          }
        }
        int added = 0;
        if (m.code.isAdd) {
          added = mergeTable(cur[t], fp, dst, &err, 0x10, false, -1, 0, &pspSuffixMap);
        } else {
          added = mergeTable(cur[t], fp, dst, &err, 0x10, true, 0x04, cid, &pspSuffixMap);
        }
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
          int sof = locateSof(b, nullptr, nullptr);
          if (sof >= 0) {
            const int ent = sof + 0x10;
            const int after = tableCount(dst);
            // replace 分支会删掉旧记录，净增量不是碎片记录数，
            // 必须按「末尾 fragN 条」定位新插入的记录。
            const int fragN = tableCount(fp);
            const int start = qMax(0, after - fragN);
            for (int i = start; i < after; ++i) {
              const int e = ent + i * 0x40;
              const qint32 pid = maxId + 1 + (i - start);
              // 字段偏移来自官方 2.0.1.1 PlayerSettingParamViewModel.cs 的
              // OpenFile/ConvertToFile（每记录 0x40 字节）：
              // PSP_ID=+0x00, CharacodeID=+0x04, Unk=+0x0C, DLC_ID=+0x30,
              // MainPSP_ID=+0x34, ReferenceCharacodeID=+0x38, Unk1=+0x3C。
              // merge 只改字符串指针与 suffixField，数值字段仍是碎片原值。
              const qint32 origRef = static_cast<qint32>(le32(b, e + 0x38));
              const qint32 origMain = static_cast<qint32>(le32(b, e + 0x34));
              pspIds.push_back(pid);
              putI32(b, e + 0x00, pid);
              putI32(b, e + 0x04, cid);
              // 官方 TitleViewModel.cs:1961-1965：引用码超出原始基表数量则
              // 指向新码，并置 Unk(+0x0C)=1。
              if (origRef > baseCharCount) {
                putI32(b, e + 0x38, cid);
                putI32(b, e + 0x0C, 1);
              }
              // 官方 1966-1969：仅当碎片原 MainPSP_ID != -1 时才改为本 mod
              // 的首个新 PSP_ID（AddedPresetIds[0]）；原本 -1 的保持 -1。
              if (origMain != -1 && !pspIds.empty())
                putI32(b, e + 0x34, pspIds.front());
              // 官方 1970：DLC_ID 恒置 -1。
              putI32(b, e + 0x30, -1);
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
        // 官方 TitleViewModel.cs:2551-2554：CSP_code 用 csp_code_replace
        // （即 PSP 的旧→新映射）改名，与 PSP_code 保持一致。
        const int added = mergeTable(cur[t], fp, dst, &err, 0x00, false, -1, 0,
                                     &pspSuffixMap);
        if (added < 0) { r.errors.append(m.name + " select: " + err); }
        else {
          QByteArray b;
          { QFile f(dst); f.open(QIODevice::ReadOnly); b = f.readAll(); }
          const int sof = locateSof(b, nullptr, nullptr);
          const int before = tableCount(cur[t]);
          const int after = tableCount(dst);
          if (sof >= 0) {
            const int ent = sof + 0x10;
            // 合并前基表已占用的 costume0 槽位（FreeSlotOnPage 语义）。
            QSet<QPair<int, int>> used;
            for (int i = 0; i < before; ++i) {
              const int e = ent + i * REC_SIZE;
              if (static_cast<int>(le32(b, e + COSTUME_OFF)) != 0) continue;
              used.insert(qMakePair(static_cast<int>(le32(b, e + PAGE_OFF)),
                                    static_cast<int>(le32(b, e + SLOT_OFF))));
            }

            int page = -1, slot = -1;
            if (!m.code.isAdd) {
              // 官方 TitleViewModel.cs:2534-2555：replace 按 RemovedCSPCodes
              // 在合并前基表里找回第一条匹配旧记录的 page/slot。
              for (int i = 0; i < before; ++i) {
                const int e = ent + i * REC_SIZE;
                const QByteArray code = recordString(b, e, 0x00, REC_SIZE);
                if (!code.isEmpty() && removedCodes.contains(code)) {
                  page = static_cast<int>(le32(b, e + PAGE_OFF));
                  slot = static_cast<int>(le32(b, e + SLOT_OFF));
                  break;
                }
              }
            }
            if (page < 0 || slot < 0) {
              // 【roster 编辑器】若该角色的注册 ini 有显式 Page/Slot
              // （EnableRosterChange=true + [CSP_code] 段），优先采用。
              // 这是 MO2 内置拖拽名单编辑器写回的分配，编译器必须尊重，
              // 否则用户拖动后仍被自动分配覆盖。
              int xp = -1, xs = -1;
              if (Roster::explicitSlotForFrag(m.frag, xp, xs)) {
                page = xp;
                slot = xs;
                // 目标格若已被别的角色占用，让位到该页下一个空槽，避免两人挤一格。
                while (used.contains(qMakePair(page, slot)) && slot < MAX_SLOT) ++slot;
                if (used.contains(qMakePair(page, slot))) {
                  page = -1;
                  slot = -1;
                }
              }
            }
            if (page < 0 || slot < 0) {
              // ADD 或 replace 未找到旧槽：Page = 最大页, Slot = 第一个空槽。
              // 官方 2605-2608：slot==25（满）则 page++、slot=1。
              if (!findFreeSelectSlot(used, page, slot)) {
                int lastPage = 0;
                for (const auto& p : used) lastPage = qMax(lastPage, p.first);
                page = lastPage + 1;
                slot = 1;
              }
            }

            // 官方 TitleViewModel.cs:2545-2557 / 2610-2621：该 mod 的所有
            // CSP 记录共享同一个 page/slot，CostumeIndex(+0x10) = i（本 mod
            // 内序号，从 0 递增）。不再按 CSP_code 分组各占一个槽位。
            for (int i = before; i < after; ++i) {
              const int e = ent + i * REC_SIZE;
              putLE32(b, e + PAGE_OFF, static_cast<quint32>(page));
              putLE32(b, e + SLOT_OFF, static_cast<quint32>(slot));
              // 官方 csp_entry.SaveInFile=true 只是 ConvertToFile 的写出过滤
              // 标记，不对应 XFBIN 记录字段；记录已随 merge 写入，无需处理。
              putLE32(b, e + COSTUME_OFF, static_cast<quint32>(i - before));
            }
            // 记录本 mod 占用的槽位，供后续 mod 的 findFreeSelectSlot / 让位判定避让。
            used.insert(qMakePair(page, slot));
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
      // replace 型角色：按 CharacodeID 删旧再插新，保持同角色只有一条记录。
      // ADD 型仍走纯追加，与官方 ADD 分支一致。
      const int added = (!m.code.isAdd && needsCharField(t))
          ? mergeTable(cur[t], fp, dst, &err, -1, true, 0x00, cid)
          : mergeTable(cur[t], fp, dst, &err);
      if (added < 0) { r.errors.append(m.name + " " + t + ": " + err); continue; }
      if (t == iconKey) {
        iconAfter = tableCount(dst);
        // 官方 2484-2486 / 3607-3609：只收本次并入且基表未有的 BaseIcon。
        collectNewPlayerIconNames(dst, iconBefore, iconAfter, basePlayerIcons,
                                  &gfxIconNames, &r.errors);
      }
      if (needsCharField(t)) {
        QByteArray b;
        { QFile f(dst); f.open(QIODevice::ReadOnly); b = f.readAll(); }
        const int sof = locateSof(b, nullptr, nullptr);
        const int after = tableCount(dst);
        const int fragN = tableCount(fp);
        const int rec = specs().at(t).rec;
        if (sof >= 0) {
          const int start = qMax(0, after - fragN);
          for (int i = start; i < after; ++i)
            putI32(b, sof + 0x10 + i * rec + 0x00, cid);
          QFile o(dst);
          if (o.open(QIODevice::WriteOnly)) o.write(b);
        }
      }
      cur[t] = dst;
      r.fragmentsMerged++;
      r.recordsAdded += added;
    }

    // duelPlayerParam：建模记录必须跟着 mod 走。此前只把它当基表原样打包，
    // 新角色虽然写进 characode，却没有对应模型记录 -> 选人只剩描边。
    {
      const QString dpFrag = m.frag + QStringLiteral("/spc/duelPlayerParam.xfbin");
      if (QFileInfo::exists(dpFrag)) {
        ++seq;
        const QString dst = rosterWork + QStringLiteral("/s") +
                            QString::number(seq, 10).rightJustified(3, QLatin1Char('0')) +
                            QStringLiteral("/duelPlayerParam.xfbin");
        QDir().mkpath(QFileInfo(dst).absolutePath());
        QString err;
        const QString dpKey = QStringLiteral("duelPlayerParam.xfbin");
        const QString dpBase = cur.count(dpKey) ? cur[dpKey]
                                                : (tc + QStringLiteral("/") + dpKey);
        if (!mergeDuelPlayerParam(dpBase, dpFrag, dst, &err)) {
          r.errors.append(m.name + " duelPlayerParam: " + err);
        } else {
          cur[QStringLiteral("duelPlayerParam.xfbin")] = dst;
          r.fragmentsMerged++;
        }
      }
    }

    // messageInfo：官方把每个 mod 的 15 语言文本表逐条追加进基表。
    // 我们此前只是原样复制基表，直接导致舍人/阿飞的技能名与奥义文本全空。
    {
      QDir md(m.frag + QStringLiteral("/message/WIN64"));
      for (const QString& lang : md.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString fp = md.filePath(lang + QStringLiteral("/messageInfo.bin.xfbin"));
        if (!QFileInfo::exists(fp)) continue;
        const QString dflt = tc + QStringLiteral("/message/WIN64/") + lang +
                             QStringLiteral("/messageInfo.bin.xfbin");
        const QString baseMsg = curMsg.count(lang) ? curMsg[lang] : dflt;
        if (!QFileInfo::exists(baseMsg)) continue;
        ++seq;
        const QString dst = rosterWork + QStringLiteral("/s") +
                            QString::number(seq, 10).rightJustified(3, QLatin1Char('0')) +
                            QStringLiteral("/msg_") + lang + QStringLiteral(".bin.xfbin");
        QDir().mkpath(QFileInfo(dst).absolutePath());
        QString err;
        const int added = mergeMessageFile(baseMsg, fp, dst, &err);
        if (added < 0) {
          r.errors.append(m.name + " message/" + lang + ": " + err);
        } else {
          curMsg[lang] = dst;
          r.fragmentsMerged++;
          r.recordsAdded += added;
        }
      }
    }

    // Costume Mod（Models/ 型）：官方 NSC 管理器会改 duelPlayerParam 的服装槽，
    // 把 model_config.ini 的 BaseModel/AwakeModel 写进角色第一个空槽，
    // 同时把 player_icon.CostumeID 设成该服装的 CostumeIndex。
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
          // 必须先复制再 patch：无论 cur 是否已指向 rosterWork，都绝不原地改
          // toolchain 基表（那样会污染下一次编译的基线）。
          const QString dpKey = QStringLiteral("duelPlayerParam.xfbin");
          const QString dpTarget = cur.count(dpKey) ? cur[dpKey]
                                                    : (tc + QStringLiteral("/") + dpKey);
          const QString dpPatched = rosterWork + QStringLiteral("/dp_patched_") +
                                    QString::number(seq, 10) + QStringLiteral(".xfbin");
          QFile::remove(dpPatched);
          int usedSlot = -1;
          if (QFile::copy(dpTarget, dpPatched)) {
            patchCostumeSlot(dpPatched, cc, bm, am, &r.errors, &usedSlot);
            cur[dpKey] = dpPatched;
          }
          // 官方 TitleViewModel：图标的 CostumeID = CSP 的 CostumeIndex。
          // 碎片没带 CSP 时退回 duelPlayerParam 刚写入的空槽下标。
          const int fragIdx = fragCostumeIndex(m.frag);
          const int iconCostume = fragIdx >= 0 ? fragIdx : usedSlot;
          if (cur.count(iconKey) && QFileInfo::exists(cur[iconKey])) {
            patchIconCostumeId(cur[iconKey], iconBefore, iconAfter, iconCostume,
                               &r.errors);
          }
        }
      }
    }
    iconBefore = iconAfter;
  }

  // 2.0.1.1 gfx 阶段：mod 图标已在循环内收集，最后追加 DefaultIcons，
  // 再按已验证的四段算法生成 gfx 并写游戏根 data/ui/flash/OTHER。
  const QString cpkAssetsStage = work + QStringLiteral("/cpk_assets");
  gfxIconNames.append(stageDefaultIcons(tc, cpkAssetsStage, &r.errors));
  const QString mergedSelectPath =
      cur.count(QStringLiteral("characterSelectParam.xfbin"))
          ? cur[QStringLiteral("characterSelectParam.xfbin")]
          : (tc + QStringLiteral("/characterSelectParam.xfbin"));
  const QByteArray charselGfx = patchedCharselGfx(tc, mergedSelectPath, &r.errors);
  const QByteArray chariconGfx = patchedChariconGfx(tc, gfxIconNames, &r.errors);
  if (gameRoot.isEmpty()) {
    r.errors.append(QStringLiteral("gameRoot empty; gfx stage skipped"));
  } else {
    writeGameRootGfx(gameRoot, work,
                     QStringLiteral("data/ui/flash/OTHER/charsel/charsel.gfx"),
                     charselGfx, &r.errors);
    writeGameRootGfx(gameRoot, work,
                     QStringLiteral("data/ui/flash/OTHER/charicon_s/charicon_s.gfx"),
                     chariconGfx, &r.errors);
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
    // 回退同样只认 MO2 根目录下的自包含工具链（相对路径基准 = MO2 根）。
    const QString tcRel = QStringLiteral("/nsc-toolchain/ParamFiles/NSC/message/WIN64");
    const QString mo2Root = QFileInfo(basePath).absolutePath();
    if (!QFileInfo(msgSrc).isDir() &&
        QFileInfo(mo2Root + tcRel).isDir()) msgSrc = mo2Root + tcRel;
    if (!QFileInfo(msgSrc).isDir() &&
        QFileInfo(basePath + tcRel).isDir()) msgSrc = basePath + tcRel;
    if (QFileInfo(msgSrc).isDir()) {
      QDirIterator mi(msgSrc, QStringList{QStringLiteral("messageInfo.bin.xfbin")},
                      QDir::Files, QDirIterator::Subdirectories);
      int nmsg = 0;
      while (mi.hasNext()) {
        const QString src0 = mi.next();
        const QString rel = QDir(msgSrc).relativeFilePath(src0);
        const QString lang = QFileInfo(QFileInfo(rel).path()).fileName();
        // 已合并 mod 文本的语言表优先，否则舍人/阿飞的技能与奥义全空。
        const QString src = curMsg.count(lang) ? curMsg[lang] : src0;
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

  // 资源：原生复刻官方 CopyFilesRecursivelyModManager（不再启动任何 NSC 程序）。
  //   - 源：<mod>/Resources/Files；data.nsc_shadowed 等价于 data
  //     （NscCompiler 投影阶段会把 data.nsc_shadowed 改名为 data）
  //   - 只收 .xfbin/.acb/.awb；.xfbin 的完整路径含官方 skipKeywords 就跳过
  //     —— 上面这些参数表由 param_files.cpk 统一提供，不能散进资源 CPK。
  //   - 目标路径保留 data/ 前缀，与官方 CPK 内结构一致。
  // 绝不散铺到游戏根 data_win32 —— 用户明确要求那里保持干净。
  const QString assetStage = work + QStringLiteral("/data_win32_modmanager");
  if (QFileInfo(assetStage).isDir()) QDir(assetStage).removeRecursively();
  QDir().mkpath(assetStage);
  int assetFiles = 0;
  static const QStringList assetSkipKeywords = {
      QStringLiteral("characode"), QStringLiteral("damageprm"),
      QStringLiteral("duelPlayerParam"), QStringLiteral("playerSettingParam"),
      QStringLiteral("skillCustomizeParam"), QStringLiteral("spSkillCustomizeParam"),
      QStringLiteral("characterSelectParam"), QStringLiteral("afterAttachObject"),
      QStringLiteral("costumeParam"), QStringLiteral("playerDoubleEffectParam"),
      QStringLiteral("cmnparam"), QStringLiteral("supportActionParam"),
      QStringLiteral("player_icon"), QStringLiteral("awakeAura"),
      QStringLiteral("appearanceAnm"), QStringLiteral("skillIndexSettingParam"),
      QStringLiteral("spTypeSupportParam"), QStringLiteral("privateCamera"),
      QStringLiteral("costumeBreakParam"), QStringLiteral("costumeBreakColorParam"),
      QStringLiteral("supportSkillRecoverySpeedParam"), QStringLiteral("damageeff"),
      QStringLiteral("effectprm"), QStringLiteral("StageInfo"),
      QStringLiteral("stageInfo"), QStringLiteral("messageInfo"),
      QStringLiteral("commandListParam"), QStringLiteral("Dictionary"),
      QStringLiteral("finalSpSkillCutIn"), QStringLiteral("flagprm"),
      QStringLiteral("hugeAwakeComboCameraParam"), QStringLiteral("meDecalParam"),
      QStringLiteral("situationVoice"), QStringLiteral("playerDecalSetting"),
      QStringLiteral("pairSpSkillCombinationParam")};
  auto copyAsset = [&](const QString& src, const QString& rel) {
    const QString suffix = QFileInfo(src).suffix().toLower();
    if (suffix != QStringLiteral("xfbin") && suffix != QStringLiteral("acb") &&
        suffix != QStringLiteral("awb")) {
      return;
    }
    if (suffix == QStringLiteral("xfbin")) {
      const QString full = QDir::toNativeSeparators(src);
      for (const QString& k : assetSkipKeywords) {
        if (full.contains(k, Qt::CaseSensitive)) return;
      }
    }
    const QString dst = assetStage + QStringLiteral("/") + rel;
    QDir().mkpath(QFileInfo(dst).absolutePath());
    if (QFile::exists(dst)) return;
    if (QFile::copy(src, dst)) ++assetFiles;
    else r.errors.append(QStringLiteral("asset copy failed: ") + rel);
  };
  static const QSet<QString> aRoots = {"spc", "spcload", "skill", "sound", "ui",
                                       "rpg", "effect", "pt", "bossNrt"};
  for (const AddMod& m : addMods) {
    // 官方路径：Resources/Files/...，其中 data.nsc_shadowed -> data
    const QString rf = m.dir + QStringLiteral("/Resources/Files");
    if (QFileInfo(rf).isDir()) {
      QDirIterator ai(rf, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
      while (ai.hasNext()) {
        const QString src = ai.next();
        QString rel = QDir(rf).relativeFilePath(src);
        if (rel.startsWith(QStringLiteral("data.nsc_shadowed/"))) {
          rel = QStringLiteral("data/") + rel.mid(18);
        }
        copyAsset(src, rel);
      }
    }
    // 兼容老式散铺模组：模组根下 skill/sound/spc/... -> CPK 内 data/...
    for (const QString& root : aRoots) {
      const QString rd = m.dir + QStringLiteral("/") + root;
      if (!QFileInfo(rd).isDir()) continue;
      QDirIterator li(rd, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
      while (li.hasNext()) {
        const QString src = li.next();
        copyAsset(src, QStringLiteral("data/") + root + QStringLiteral("/") +
                           QDir(rd).relativeFilePath(src));
      }
    }
  }
  r.assetsScattered = assetFiles;
  // 所有产物只写 MO2 实例域的 staging，绝不写游戏物理根。
  const QString api = stagingRoot + QStringLiteral("/base_game");
  QDir().mkpath(api);
  if (assetFiles > 0) {
    const QString assetCpk = work + QStringLiteral("/data_win32_modmanager.cpk");
    QString packErr2;
    if (packCpk(yac, assetStage, assetCpk, &packErr2)) {
      const QString dst = api + QStringLiteral("/data_win32_modmanager.cpk");
      QFile::remove(dst);
      if (!QFile::copy(assetCpk, dst)) {
        r.errors.append(QStringLiteral("asset CPK publish failed: ") + dst);
      }
      QString ie;
      if (!writeCpkInfo(dst, 33, &ie)) r.errors.append(ie);
    } else {
      r.errors.append("asset CPK pack failed: " + packErr2);
    }
  }

  // 产物先落 staging，随后由 publishStagingToGameRoot 统一发布到游戏根。
  // 游戏根 moddingapi/param/NSC 基线由部署时一次性恢复，编译链不再触碰它。

  const QString paramDst = api + QStringLiteral("/param_files.cpk");
  if (QFileInfo::exists(paramDst)) QFile::remove(paramDst);
  if (!QFile::copy(cpk, paramDst)) {
    r.errors.append(QStringLiteral("param CPK publish failed: ") + paramDst);
  }
  QString ie;
  if (!writeCpkInfo(paramDst, 34, &ie)) r.errors.append(ie);
  r.cpkPath = paramDst;

  // 官方固定 CPK（resources_modmanager / cpk_assets）：内容与模组无关，
  // 从本地官方产物模板幂等复制到 staging。模板缺失时不伪造空 CPK。
  {
    // 两个固定 CPK 与模组无关、本来就在游戏根 moddingapi/mods/base_game，
    // 直接就地复用（size 相同则跳过），不需要任何额外模板目录。
    const QStringList tpls = {
        gameRoot + QStringLiteral("/moddingapi/mods/base_game"),
        backupRoot + QStringLiteral("/cpk_baseline")};
    const struct { const char* name; int prio; } fixed[] = {
        {"resources_modmanager.cpk", 31},
        {"cpk_assets.cpk", 32},
    };
    for (const auto& f : fixed) {
      const QString dst = api + QStringLiteral("/") + QString::fromLatin1(f.name);
      for (const QString& tpl : tpls) {
        const QString src = tpl + QStringLiteral("/") + QString::fromLatin1(f.name);
        if (!QFileInfo(src).isFile()) continue;
        if (!QFileInfo::exists(dst) || QFileInfo(src).size() != QFileInfo(dst).size()) {
          QFile::remove(dst);
          QFile::copy(src, dst);
        }
        break;
      }
      if (QFileInfo::exists(dst)) {
        QString e2;
        if (!writeCpkInfo(dst, f.prio, &e2)) r.errors.append(e2);
      } else {
        r.errors.append(QStringLiteral("baseline CPK template missing: ") +
                        QString::fromLatin1(f.name));
      }
    }
  }

  // 2.0.1.1 成功版的 cpk_assets.cpk 极简：只含 DefaultIcons 的
  // data/ui/flash/OTHER/charicon_s/<name>_charicon_s.xfbin。
  // 固定模板复制逻辑保持不动；若 stage 有图标，则用 stage 重新打包覆盖它。
  {
    QDirIterator di(cpkAssetsStage, QDir::Files, QDirIterator::Subdirectories);
    if (di.hasNext()) {
      const QString made = work + QStringLiteral("/cpk_assets_dynamic.cpk");
      QString packErr3;
      if (packCpk(yac, cpkAssetsStage, made, &packErr3)) {
        const QString dst = api + QStringLiteral("/cpk_assets.cpk");
        QFile::remove(dst);
        if (!QFile::copy(made, dst)) {
          r.errors.append(QStringLiteral("cpk_assets publish failed: ") + dst);
        } else {
          QString ie3;
          if (!writeCpkInfo(dst, 32, &ie3)) r.errors.append(ie3);
        }
      } else {
        r.errors.append(QStringLiteral("cpk_assets pack failed: ") + packErr3);
      }
    }
  }
  r.ok = true;
  return r;
}

}  // namespace Cpk
}  // namespace nsc
