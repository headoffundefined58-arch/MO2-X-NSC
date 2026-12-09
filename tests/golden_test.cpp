// 离线 golden test：不启动游戏、不依赖 MO2，只验证 ConvertToFile 式整表重建。
//
// 三个检查点（对应方案 §Step 3）：
//   ① base + frag 重建后与 21:24 官方好产物逐字节相同（4 个官方不透明校验字归一化）；
//   ② 新 characode 能追加进 4 字节内联码表；
//   ③ 选人表空位分配遵守 page[0,7] / slot[1,24]（好产物 page7/slot13 后应给 slot14）。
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
  std::printf("golden test: %s\n", ok ? "ALL PASS" : "FAILED");
  return ok ? 0 : 1;
}
