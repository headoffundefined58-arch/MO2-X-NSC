#include "nsc_icon_source.h"

#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

namespace nsc {
namespace IconSource {

IconSource::IconSource(const QString& modsRoot) : m_modsRoot(modsRoot) {}

QByteArray IconSource::readFile(const QString& path)
{
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return QByteArray();
  const QByteArray b = f.readAll();
  f.close();
  return b;
}

/// xorshift128 密钥流：seed 4 个小端 uint32 (x,y,z,w)。
/// 输出 = seed 原样 16 字节 + 每轮 w' = w^(w>>19)^t^(t>>8), t=x^(x<<11)。
static QByteArray xorshift128Stream(const QByteArray& seed, int len)
{
  if (seed.size() < 16 || len <= 0) return QByteArray();
  auto le32 = [&](int o) -> quint32 {
    return quint32(quint8(seed[o])) | (quint32(quint8(seed[o + 1])) << 8) |
           (quint32(quint8(seed[o + 2])) << 16) | (quint32(quint8(seed[o + 3])) << 24);
  };
  quint32 x = le32(0), y = le32(4), z = le32(8), w = le32(12);
  QByteArray out;
  out.reserve(len);
  out.append(seed.left(16));
  while (out.size() < len) {
    const quint32 t = x ^ (x << 11);
    x = y; y = z; z = w;
    w = w ^ (w >> 19) ^ t ^ (t >> 8);
    for (int i = 0; i < 4 && out.size() < len; ++i)
      out.append(char(quint8(w >> (8 * i))));
  }
  return out;
}

QByteArray IconSource::decodeXfbin(const QByteArray& raw)
{
  if (raw.size() < 4) return QByteArray();
  if (raw.startsWith("NUCC")) return raw;  // 明文

  // seed = 密文头16字节 XOR 固定明文头
  static const unsigned char kPlainHead[16] = {
      0x4e,0x55,0x43,0x43, 0x00,0x00,0x00,0x79,
      0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00};
  if (raw.size() < 16) return QByteArray();
  QByteArray seed(16, Qt::Uninitialized);
  for (int i = 0; i < 16; ++i)
    seed[i] = char(quint8(raw[i]) ^ kPlainHead[i]);

  const QByteArray ks = xorshift128Stream(seed, raw.size());
  QByteArray out(raw.size(), Qt::Uninitialized);
  for (int i = 0; i < raw.size(); ++i)
    out[i] = char(quint8(raw[i]) ^ quint8(ks[i]));
  // 解密正确则头部必为 NUCC
  if (!out.startsWith("NUCC")) return QByteArray();
  return out;
}

QByteArray IconSource::firstPng(const QByteArray& xfbinPlain)
{
  static const QByteArray kSig("\x89\x50\x4E\x47\x0D\x0A\x1A\x0A", 8);
  static const QByteArray kIend("\x49\x45\x4E\x44\xAE\x42\x60\x82", 8);
  const int s = xfbinPlain.indexOf(kSig);
  if (s < 0) return QByteArray();
  const int e = xfbinPlain.indexOf(kIend, s);
  if (e < 0) return QByteArray();
  return xfbinPlain.mid(s, e + 8 - s);
}

/// 从 player_icon.xfbin 明文解析 costume -> icon_id。
/// 文件尾部的 icon id 表：每 costume 3 个 4 字符 id（main/awa/sp）连续排列。
/// 例：kus1 kuv1 ksn1 | ksn8 kuv1 ksn1 | ksno kuv1 ksn1 | kus2 kuv1 ksn1
QMap<int, QByteArray> IconSource::iconIdsByCostume(const QByteArray& plain)
{
  QMap<int, QByteArray> out;
  if (!plain.startsWith("NUCC")) return out;

  // 扫全文件找 4 字符 [a-z0-9_] 后跟 \0 的 id，取最后 >=3 个的连续块。
  QList<QByteArray> ids;
  const int n = plain.size();
  for (int i = 0; i + 4 < n; ++i) {
    bool ok = true;
    for (int j = 0; j < 4; ++j) {
      const unsigned char c = quint8(plain[i + j]);
      const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
      if (!alnum) { ok = false; break; }
    }
    if (!ok || quint8(plain[i + 4]) != 0) continue;
    // 跳过 XFBIN 头/索引结构里的噪声 id：nary/ndex/icon/age0/ndex
    // 固定出现在偏移 93/122/163/169/175；真正的 icon id 表在偏移 >= 250。
    if (i < 250) continue;
    ids.append(plain.mid(i, 4));
    i += 4;  // 跳过该 id 的 4 字符，避免重叠匹配
  }
  if (ids.isEmpty()) return out;

  // id 表按 3 个一组；组序号 = costume。
  for (int c = 0; c * 3 < ids.size(); ++c) {
    const QByteArray& id = ids.at(c * 3);
    if (!id.isEmpty()) out.insert(c, id);
  }
  return out;
}

QByteArray IconSource::modPrimaryPng(const QString& modDir)
{
  const auto it = m_primary.constFind(modDir);
  if (it != m_primary.constEnd()) return it.value();

  QByteArray result;
  // charicon_p/p_*.xfbin 优先（252x192 大头像，与 NSC 角色编辑器一致）
  QStringList cands;
  QDirIterator itP(modDir, QStringList{QStringLiteral("*.xfbin")},
                   QDir::Files, QDirIterator::Subdirectories);
  while (itP.hasNext()) {
    const QString p = itP.next();
    const QString low = p.toLower();
    if (low.contains(QStringLiteral("charicon_p/")) &&
        QFileInfo(p).fileName().startsWith(QStringLiteral("p_"), Qt::CaseInsensitive))
      cands.append(p);
  }
  cands.sort();
  for (const QString& p : cands) {
    const QByteArray dec = decodeXfbin(readFile(p));
    if (dec.isEmpty()) continue;
    const QByteArray png = firstPng(dec);
    if (!png.isEmpty()) { result = png; break; }
  }
  m_primary.insert(modDir, result);
  return result;
}

QByteArray IconSource::iconPng(const QString& modDir, const QByteArray& code)
{
  const QString key = modDir + QLatin1Char('|') + QString::fromUtf8(code);
  const auto it = m_cache.constFind(key);
  if (it != m_cache.constEnd()) return it.value();

  QByteArray result;

  // 0) 直连：ADD mod 普遍把角色头像命名为 <base>_charicon_s.xfbin（base = code
  // 去掉 costume 两位数字 / _000001 后缀），不依赖 player_icon.xfbin。
  // 例：8tnr_charicon_s.xfbin、kus1_charicon_s.xfbin、3ssk_s3_charicon_s.xfbin。
  // 这正是 NSC 编辑器在「未编译」时就能显示 ADD 图标的来源。
  QStringList bases;
  QString codeStr = QString::fromUtf8(code);
  bases.append(codeStr);
  // 去 _000001... 后缀
  const int us = codeStr.indexOf(QStringLiteral("_0000"));
  if (us > 0) bases.append(codeStr.left(us));
  // 去末两位 costume 数字（kush02 -> kush；8tnr_lx00 -> 8tnr_lx）
  if (codeStr.size() > 2) {
    bool ok = false;
    codeStr.right(2).toInt(&ok);
    if (ok) bases.append(codeStr.left(codeStr.size() - 2));
  }
  // 前 4 位 characode base（8tnr_lx00 -> 8tnr；与 <base>_charicon_s.xfbin 对应）
  if (codeStr.size() >= 4) bases.append(codeStr.left(4));
  for (const QString& b : bases) {
    if (b.isEmpty()) continue;
    QDirIterator itD(modDir, QStringList{QStringLiteral("*.xfbin")},
                     QDir::Files, QDirIterator::Subdirectories);
    while (itD.hasNext()) {
      const QString p = itD.next();
      const QString fn = QFileInfo(p).fileName();
      const bool isS = fn.compare(b + QStringLiteral("_charicon_s.xfbin"), Qt::CaseInsensitive) == 0;
      const bool isP = fn.compare(QStringLiteral("p_") + b + QStringLiteral(".xfbin"), Qt::CaseInsensitive) == 0;
      if (!isS && !isP) continue;
      const QByteArray dec = decodeXfbin(readFile(p));
      const QByteArray png = firstPng(dec);
      if (!png.isEmpty()) { result = png; break; }
    }
    if (!result.isEmpty()) break;
  }

  // 1) 回退：找 player_icon.xfbin -> cost -> icon_id
  QString playerIconPath;
  QDirIterator itPI(modDir, QStringList{QStringLiteral("player_icon.xfbin")},
                    QDir::Files, QDirIterator::Subdirectories);
  if (itPI.hasNext()) playerIconPath = itPI.next();

  if (!playerIconPath.isEmpty()) {
    const QByteArray dec = decodeXfbin(readFile(playerIconPath));
    const QMap<int, QByteArray> ids = iconIdsByCostume(dec);

    // costume 序号：取 code 末两位（kush01 -> 1）；无数字则 0。
    int costume = 0;
    if (code.size() >= 2) {
      bool ok = false;
      const int v = code.right(2).toInt(&ok);
      if (ok && v >= 0 && v <= 31) costume = v;
    }
    const QByteArray id = ids.value(costume, ids.value(0));
    if (!id.isEmpty()) {
      // 找 charicon_p/p_<id>.xfbin 或 charicon_s/<id>_charicon_s.xfbin
      QDirIterator itC(modDir, QStringList{QStringLiteral("*.xfbin")},
                       QDir::Files, QDirIterator::Subdirectories);
      while (itC.hasNext()) {
        const QString p = itC.next();
        const QString fn = QFileInfo(p).fileName();
        const QString low = p.toLower();
        const bool isP = low.contains(QStringLiteral("charicon_p/")) &&
                         fn.compare(QStringLiteral("p_") + QString::fromUtf8(id),
                                   Qt::CaseInsensitive) == 0;
        const bool isS = low.contains(QStringLiteral("charicon_s/")) &&
                         fn.compare(QString::fromUtf8(id) + QStringLiteral("_charicon_s.xfbin"),
                                   Qt::CaseInsensitive) == 0;
        if (!isP && !isS) continue;
        const QByteArray dec2 = decodeXfbin(readFile(p));
        if (dec2.isEmpty()) continue;
        const QByteArray png = firstPng(dec2);
        if (!png.isEmpty()) { result = png; break; }
      }
    }
  }

  // 2) 不再用 charicon_p 排序第一个当兜底：那可能是别的角色（如卡卡西模组
  // 取到 2lar）。找不到匹配 icon_id 就返回空，由调用方回退内嵌原版头像。

  m_cache.insert(key, result);
  return result;
}

}  // namespace IconSource
}  // namespace nsc
