#include "nsc_cpkwrite.h"

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QStringList>

#include <cstring>
#include <vector>

namespace nsc {
namespace CpkWrite {

// CRI UTF 表（大端）：
//   @UTF + table_size(4) + ver(2) + rows_off(2) + str_off(4) + data_off(4)
//   + name_off(4) + col_count(2) + row_width(2) + row_count(4)
//   + [col defs @0x20] + [string pool] + [data pool] + [rows]
// 关键：表内所有偏移相对 table_start+8；列定义从 +0x20 起 => 相对偏移 0x18。
// 字符串列的值偏移与列名共用同一个 string pool。
namespace {

void put16(QByteArray& b, quint16 v)
{
  const char p[2] = {static_cast<char>(v >> 8), static_cast<char>(v)};
  b.append(p, 2);
}
void put32(QByteArray& b, quint32 v)
{
  const char p[4] = {static_cast<char>(v >> 24), static_cast<char>(v >> 16),
                     static_cast<char>(v >> 8), static_cast<char>(v)};
  b.append(p, 4);
}
void put64(QByteArray& b, quint64 v)
{
  put32(b, static_cast<quint32>(v >> 32));
  put32(b, static_cast<quint32>(v & 0xFFFFFFFF));
}
void put8(QByteArray& b, quint8 v) { b.append(static_cast<char>(v)); }

enum ColType { T_U8 = 0, T_U16 = 2, T_U32 = 4, T_U64 = 6, T_STR = 0xA, T_DATA = 0xB };
int typeSize(int t)
{
  switch (t) {
    case T_U8: return 1;
    case T_U16: return 2;
    case T_U32: return 4;
    case T_U64: return 8;
    case T_STR: return 4;
    case T_DATA: return 8;
    default: return 4;
  }
}

struct Column {
  QString name;
  int type;
  QByteArray constant;              // 非空 = const 列
  QVector<QByteArray> values;       // 非 const 列每行值
};

/// 构造 @UTF 表。strPool 由调用方传入并会被追加列名；字符串值偏移必须指向同一池。
QByteArray buildUtf(const QString& tag, const QVector<Column>& cols,
                    int rowCount, QByteArray& strPool)
{
  QMap<QString, quint32> noff;
  for (const Column& c : cols) {
    if (c.name.isEmpty()) continue;
    if (!noff.contains(c.name)) {
      noff[c.name] = static_cast<quint32>(strPool.size());
      strPool.append(c.name.toUtf8());
      strPool.append('\0');
    }
  }

  QByteArray colDefs;
  for (const Column& c : cols) {
    quint8 ft = static_cast<quint8>(c.type);
    if (!c.name.isEmpty()) ft |= 0x10;
    if (!c.constant.isEmpty()) ft |= 0x20;
    else ft |= 0x40;
    put8(colDefs, ft);
    if (!c.name.isEmpty()) put32(colDefs, noff.value(c.name, 0));
    if (!c.constant.isEmpty()) {
      colDefs.append(c.constant.leftJustified(typeSize(c.type), '\0', true));
    }
  }

  QByteArray rows;
  for (int r = 0; r < rowCount; ++r) {
    for (const Column& c : cols) {
      if (!c.constant.isEmpty()) continue;
      const QByteArray v = (r < c.values.size()) ? c.values[r] : QByteArray();
      rows.append(v.leftJustified(typeSize(c.type), '\0', true));
    }
  }

  const int stroff = 0x18 + colDefs.size();
  const int dataoff = stroff + strPool.size();
  const int rowsoff = dataoff;  // data pool 空

  QByteArray utf;
  utf.append("@UTF");
  put32(utf, static_cast<quint32>(rowsoff + rows.size()));  // table_size = len-8
  put16(utf, 0);
  put16(utf, static_cast<quint16>(rowsoff));
  put32(utf, static_cast<quint32>(stroff));
  put32(utf, static_cast<quint32>(dataoff));
  put32(utf, 0);
  put16(utf, static_cast<quint16>(cols.size()));
  put16(utf, static_cast<quint16>(rowCount ? rows.size() / rowCount : 0));
  put32(utf, static_cast<quint32>(rowCount));
  utf.append(colDefs);
  utf.append(strPool);
  utf.append(rows);

  if (tag.isEmpty()) return utf;
  QByteArray chunk;
  chunk.append(tag.toUtf8().leftJustified(4, ' ', true));
  put32(chunk, 0xFF);
  put32(chunk, static_cast<quint32>(utf.size()));
  put32(chunk, 0);
  chunk.append(utf);
  return chunk;
}

QByteArray encU8(quint8 v) { QByteArray b; put8(b, v); return b; }
QByteArray encU16(quint16 v) { QByteArray b; put16(b, v); return b; }
QByteArray encU32(quint32 v) { QByteArray b; put32(b, v); return b; }
QByteArray encU64(quint64 v) { QByteArray b; put64(b, v); return b; }
QByteArray encStr(const QString& s, QByteArray& pool)
{
  const quint32 off = static_cast<quint32>(pool.size());
  pool.append(s.toUtf8());
  pool.append('\0');
  return encU32(off);
}

Column col(const QString& name, int type) { return Column{name, type, QByteArray(), {}}; }
Column constCol(const QString& name, int type, const QByteArray& val)
{
  return Column{name, type, val, {}};
}

}  // namespace

bool writeCpk(const QVector<Entry>& entries, const QString& outPath, QString* err)
{
  if (entries.isEmpty()) {
    if (err) *err = "no entries";
    return false;
  }

  const quint64 ALIGN = 2048;
  struct Item {
    QByteArray data;
    QString dir;
    QString name;
    quint64 offset;
  };
  QVector<Item> items;
  QByteArray content;
  for (const Entry& e : entries) {
    QFile f(e.srcPath);
    if (!f.open(QIODevice::ReadOnly)) {
      if (err) *err = "open failed: " + e.srcPath;
      return false;
    }
    Item it;
    it.data = f.readAll();
    const int slash = e.arcPath.lastIndexOf(QLatin1Char('/'));
    it.dir = slash >= 0 ? e.arcPath.left(slash) : QString();
    it.name = slash >= 0 ? e.arcPath.mid(slash + 1) : e.arcPath;
    it.offset = static_cast<quint64>(content.size());
    content.append(it.data);
    items.append(it);
  }
  const quint64 contentSize = static_cast<quint64>(content.size());
  const quint64 contentOff = ALIGN;
  const quint64 tocOff = contentOff + ((contentSize + ALIGN - 1) / ALIGN) * ALIGN;

  // TOC：列名与字符串值共用 pool
  QByteArray pool;
  const QStringList tocNames = {"DirName", "FileName", "FileSize", "ExtractSize",
                                "FileOffset", "ID", "UserString"};
  for (const QString& nm : tocNames) {
    pool.append(nm.toUtf8());
    pool.append('\0');
  }
  QVector<Column> tcols;
  for (const QString& nm : tocNames) {
    const int t = nm == "FileSize" || nm == "ExtractSize" || nm == "ID" ? T_U32
                : nm == "FileOffset" ? T_U64 : T_STR;
    tcols.append(col(nm, t));
  }
  for (int i = 0; i < items.size(); ++i) {
    tcols[0].values.append(encStr(items[i].dir, pool));
    tcols[1].values.append(encStr(items[i].name, pool));
    tcols[2].values.append(encU32(static_cast<quint32>(items[i].data.size())));
    tcols[3].values.append(encU32(static_cast<quint32>(items[i].data.size())));
    tcols[4].values.append(encU64(items[i].offset));
    tcols[5].values.append(encU32(static_cast<quint32>(i)));
    tcols[6].values.append(encU32(0xFFFFFFFF));
  }
  QByteArray toc = buildUtf(QStringLiteral("TOC "), tcols, items.size(), pool);

  QByteArray emptyPool;
  QByteArray etoc = buildUtf(QStringLiteral("ETOC"), QVector<Column>(), 0, emptyPool);
  const quint64 etocOff = tocOff + toc.size();

  // 头 @UTF（35 列 const）——只用官方 CPKLoader 需要的字段
  QVector<Column> h;
  auto addC = [&](const QString& name, int t, quint64 v) {
    QByteArray cv;
    if (t == T_U64) cv = encU64(v);
    else if (t == T_U32) cv = encU32(static_cast<quint32>(v));
    else if (t == T_U16) cv = encU16(static_cast<quint16>(v));
    else cv = encU8(static_cast<quint8>(v));
    h.append(constCol(name, t, cv));
  };
  auto addN = [&](const QString& name, int t) {
    h.append(constCol(name, t, QByteArray(typeSize(t), '\0')));
  };
  addC("UpdateDateTime", T_U64, 1);
  addN("FileSize", T_U64);
  addC("ContentOffset", T_U64, contentOff);
  addC("ContentSize", T_U64, contentSize);
  addC("TocOffset", T_U64, tocOff);
  addC("TocSize", T_U64, toc.size());
  addN("TocCrc", T_U32);
  addC("EtocOffset", T_U64, etocOff);
  addC("EtocSize", T_U64, etoc.size());
  addN("ItocOffset", T_U64); addN("ItocSize", T_U64); addN("ItocCrc", T_U32);
  addN("GtocOffset", T_U64); addN("GtocSize", T_U64); addN("GtocCrc", T_U32);
  addC("EnabledPackedSize", T_U64, contentSize);
  addC("EnabledDataSize", T_U64, contentSize);
  addN("TotalDataSize", T_U64); addN("Tocs", T_DATA);
  addC("Files", T_U32, static_cast<quint32>(items.size()));
  addC("Groups", T_U32, 0); addC("Attrs", T_U32, 0);
  addN("TotalFiles", T_U32); addN("Directories", T_U32); addN("Updates", T_U32);
  addC("Version", T_U16, 7); addC("Revision", T_U16, 2);
  addC("Align", T_U64, ALIGN); addC("Sorted", T_U8, 1); addN("EID", T_U8);
  addC("CpkMode", T_U32, 1);
  addN("Tvers", T_STR); addN("Comment", T_STR);
  addC("Codec", T_U8, 0); addC("DpkItoc", T_U8, 0);

  QByteArray hpool;
  QByteArray header = buildUtf(QString(), h, 1, hpool);
  header = header.leftJustified(static_cast<int>(ALIGN), '\0', true);

  // 容器头："CPK " + 0xFF + header_size + 0（大端）
  QByteArray container;
  container.append("CPK ");
  put32(container, 0xFF);
  put32(container, static_cast<quint32>(header.size()));
  put32(container, 0);

  QByteArray out = container;
  out.append(header);
  out.append(content);
  out = out.leftJustified(static_cast<int>(tocOff), '\0', true);
  out.append(toc);
  out.append(etoc);

  QFile fo(outPath);
  if (!fo.open(QIODevice::WriteOnly)) {
    if (err) *err = "write failed: " + outPath;
    return false;
  }
  fo.write(out);
  fo.close();
  return true;
}

}  // namespace CpkWrite
}  // namespace nsc
