// 离线 golden test：不启动游戏、不依赖 MO2，只验证 ConvertToFile 式整表重建。
//
// 四个检查点（对应方案 §Step 3）：
//   ① base + frag 重建后与 21:24 官方好产物逐字节相同（4 个官方不透明校验字归一化）；
//   ② 新 characode 能追加进 4 字节内联码表；
//   ③ 选人表空位分配遵守 page[0,7] / slot[1,24]（好产物 page7/slot13 后应给 slot14）；
//   ④ 多字符串字段表（skillCustomizeParam 13 字段）重建后字符串全保留、零悬空指针
//      —— 黑屏回归根因：统计探测阈值漏掉低频字段，重建后其指针悬空。
//
// 用法：golden_test <fixture-dir>（默认取当前目录下的 tests/golden）

#include "nsc_cpk.h"

#include <QCoreApplication>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdio>
#include <cstring>

namespace {

bool readFile(const QString& path, QByteArray* out)
{
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return false;
  *out = f.readAll();
  return true;
}

quint32 be32(const QByteArray& b, int off)
{
  if (off < 0 || off + 4 > b.size()) return 0;
  const uchar* p = reinterpret_cast<const uchar*>(b.constData() + off);
  return (quint32(p[0]) << 24) | (quint32(p[1]) << 16) | (quint32(p[2]) << 8) | p[3];
}

quint32 le32(const QByteArray& b, int off)
{
  if (off < 0 || off + 4 > b.size()) return 0;
  quint32 v = 0;
  std::memcpy(&v, b.constData() + off, 4);
  return v;
}

// 官方管理器每次重建都会重写 4 个 0x79xxxx 私有校验字：
// 头部 sof-0x20 / sof-0x14 / sof-0x8，以及 trailer+9 处 3 字节。
// 原版基表与好产物在这些字上不同但都能进标题，故归一化后比较全部字节。
void normalizeOpaque(QByteArray& b, int sof)
{
  for (int o : {sof - 0x20, sof - 0x14, sof - 0x08}) {
    if (o >= 0 && o + 4 <= b.size()) {
      for (int i = 0; i < 4; ++i) b[o + i] = 0;
    }
  }
  const int t = b.size() - 20 + 9;
  if (t >= 0 && t + 3 <= b.size()) {
    for (int i = 0; i < 3; ++i) b[t + i] = 0;
  }
}

bool checkRebuild(const QString& dir, const QString& tmp)
{
  // mergeTable 按 base 文件名查 spec 表，夹具带 .base. 后缀，需按正式表名暂存。
  const QString baseSrc = dir + QStringLiteral("/characterSelectParam.base.xfbin");
  const QString base = tmp + QStringLiteral("/characterSelectParam.xfbin");
  const QString frag = dir + QStringLiteral("/characterSelectParam.frag.xfbin");
  const QString gold = dir + QStringLiteral("/characterSelectParam.golden.xfbin");
  const QString out = tmp + QStringLiteral("/rebuilt.xfbin");
  if (!QFile::copy(baseSrc, base)) {
    std::fprintf(stderr, "FAIL 0 stage base fixture failed\n");
    return false;
  }
  QString err;
  const int added = nsc::Cpk::rebuildTableFile(base, frag, out, &err);
  if (added != 3) {
    std::fprintf(stderr, "FAIL 1a rebuildTableFile added=%d err=%s\n", added,
                 qPrintable(err));
    return false;
  }
  QByteArray a, b;
  if (!readFile(out, &a) || !readFile(gold, &b)) {
    std::fprintf(stderr, "FAIL 1b read output/golden\n");
    return false;
  }
  normalizeOpaque(a, 0x130);
  normalizeOpaque(b, 0x130);
  if (a != b) {
    int first = -1;
    for (int i = 0; i < qMin(a.size(), b.size()); ++i) {
      if (a[i] != b[i]) { first = i; break; }
    }
    std::fprintf(stderr, "FAIL 1c byte mismatch: out=%lld gold=%lld first=%d\n",
                 static_cast<long long>(a.size()),
                 static_cast<long long>(b.size()), first);
    return false;
  }
  std::printf("PASS 1  rebuild bytes == official golden (normalized)\n");
  return true;
}

bool checkCharacode(const QString& dir, const QString& tmp)
{
  const QString out = tmp + QStringLiteral("/characode.out.xfbin");
  QString err;
  if (!nsc::Cpk::mergeCharacodeFile(dir + QStringLiteral("/characode.base.xfbin"),
                                    QStringLiteral("9nrq00"), out, &err)) {
    std::fprintf(stderr, "FAIL 2a mergeCharacodeFile: %s\n", qPrintable(err));
    return false;
  }
  QByteArray b;
  if (!readFile(out, &b)) return false;
  const int sof = 0x34 + static_cast<int>(be32(b, 0x10));
  const int n = static_cast<int>(le32(b, sof + 4));
  bool found = false;
  for (int i = 0; i < n; ++i) {
    if (b.mid(sof + 8 + i * 8, 4).trimmed() == QByteArray("9nrq")) {
      found = true;
      break;
    }
  }
  if (!found) {
    std::fprintf(stderr, "FAIL 2b new characode 9nrq not registered\n");
    return false;
  }
  std::printf("PASS 2  characode append + registration\n");
  return true;
}

bool checkSlots(const QString& dir)
{
  const QString gold = dir + QStringLiteral("/characterSelectParam.golden.xfbin");
  int page = -1, slot = -1;
  if (!nsc::Cpk::nextSelectSlot(gold, page, slot)) {
    std::fprintf(stderr, "FAIL 3a nextSelectSlot failed\n");
    return false;
  }
  // 好产物最后两条占用 page7/slot13、slot 按 costume 递增；下一空位应在 page7 内。
  if (page != 7 || slot != 14) {
    std::fprintf(stderr, "FAIL 3b next slot = %d/%d, expected 7/14\n", page, slot);
    return false;
  }
  QByteArray b;
  if (!readFile(gold, &b)) return false;
  const int sof = 0x130;
  const int n = static_cast<int>(le32(b, sof + 4));
  const int ent = sof + 0x10;
  for (int i = 0; i < n; ++i) {
    const int e = ent + i * 0x140;
    const int pg = static_cast<int>(le32(b, e + 0x08));
    const int sl = static_cast<int>(le32(b, e + 0x0C));
    const int co = static_cast<int>(le32(b, e + 0x10));
    if (pg < 0 || pg > 7 || sl < 1 || sl > 24 || co < 0 || co > 15) {
      std::fprintf(stderr, "FAIL 3c record %d out of range: %d/%d/%d\n", i, pg, sl, co);
      return false;
    }
  }
  std::printf("PASS 3  page/slot/costume within 0-7 / 1-24 / 0-15\n");
  return true;
}

// 检查点 4：探测字段表（fieldsKnown=false）必须探出全部真实字符串字段。
// 0.9 阈值只会探到 skillCustomizeParam 的 0x48，漏掉 0x78/0x168/0x198，
// 导致游戏读技能数据越界黑屏 —— 这是本次黑屏回归的根因，必须锁死。
bool checkDetectedFields(const QString& dir, const QString& tmp)
{
  const QString base = dir + QStringLiteral("/skillCustomizeParam.xfbin");
  const int count = nsc::Cpk::probeStringFieldCount(base);
  if (count != 13) {
    std::fprintf(stderr, "FAIL 4a string fields = %d, expected 13\n", count);
    return false;
  }

  const QString frag = dir + QStringLiteral("/skillCustomizeParam.frag.xfbin");
  const QString localBase = tmp + QStringLiteral("/skillCustomizeParam.xfbin");
  if (!QFile::copy(base, localBase)) {
    std::fprintf(stderr, "FAIL 4b stage base failed\n");
    return false;
  }
  const QString out = tmp + QStringLiteral("/skillCustomize.rebuilt.xfbin");
  QString err;
  const int added = nsc::Cpk::rebuildTableFile(localBase, frag, out, &err);
  if (added != 1) {
    std::fprintf(stderr, "FAIL 4c rebuild added=%d err=%s\n", added, qPrintable(err));
    return false;
  }
  QByteArray b;
  if (!readFile(out, &b)) {
    std::fprintf(stderr, "FAIL 4d read rebuilt\n");
    return false;
  }
  // 新增记录的所有字符串都应出现在紧凑池里。
  for (const char* s : {"c_jyu_641", "c_jyu_8tnr_1", "c_jyu_8tnr_3", "c_jyu_8tnr_4"}) {
    if (!b.contains(s)) {
      std::fprintf(stderr, "FAIL 4e missing string %s in rebuilt table\n", s);
      return false;
    }
  }
  // 关键：验证 13 个字段里每个非空指针都指向紧凑池内的可打印串。
  // 旧实现只处理探测到的 1 个字段，其余 12 个字段指针悬空 -> 黑屏。
  const int sof = 0x12c, rec = 0x1c8, n = static_cast<int>(le32(b, sof + 4));
  const int ent = sof + 0x10;
  const int poolStart = ent + n * rec;
  const int poolEnd = b.size() - 20;
  const int fields[] = {0x48, 0x58, 0x68, 0x78, 0x88, 0x98, 0xA8,
                        0xC8, 0xD8, 0x168, 0x188, 0x198, 0x1B8};
  int dangling = 0;
  for (int i = 0; i < n; ++i) {
    for (int fo : fields) {
      const int e = ent + i * rec;
      const quint32 off = le32(b, e + fo);
      if (!off) continue;
      const qint64 t = static_cast<qint64>(e) + fo + off;
      if (t < poolStart || t >= poolEnd) { ++dangling; continue; }
      const int z = b.indexOf('\0', static_cast<int>(t));
      if (z < 0 || z >= poolEnd || z == t) { ++dangling; continue; }
    }
  }
  if (dangling > 0) {
    std::fprintf(stderr, "FAIL 4f %d dangling string pointers in rebuilt table\n", dangling);
    return false;
  }
  std::printf("PASS 4  13-field table: all strings kept, 0 dangling pointers\n");
  return true;
}

}  // namespace

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);
  QString dir = (argc > 1) ? QString::fromLocal8Bit(argv[1])
                           : QStringLiteral("tests/golden");
  if (!QFileInfo(dir + QStringLiteral("/characterSelectParam.base.xfbin")).isFile()) {
    dir = QCoreApplication::applicationDirPath() + QStringLiteral("/../tests/golden");
  }
  QTemporaryDir tmp;
  if (!tmp.isValid()) {
    std::fprintf(stderr, "FAIL: cannot create temp dir\n");
    return 2;
  }
  bool ok = true;
  ok = checkRebuild(dir, tmp.path()) && ok;
  ok = checkCharacode(dir, tmp.path()) && ok;
  ok = checkSlots(dir) && ok;
  ok = checkDetectedFields(dir, tmp.path()) && ok;
  std::printf("golden test: %s\n", ok ? "ALL PASS" : "FAILED");
  return ok ? 0 : 1;
}
