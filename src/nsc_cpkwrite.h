#pragma once

#include <QString>
#include <QVector>

namespace nsc {
namespace CpkWrite {

/// 一个待打包的文件：归档内相对路径 + 磁盘源路径
struct Entry {
  QString arcPath;  ///< 如 "data/spc/characode.bin.xfbin"
  QString srcPath;  ///< 磁盘上的源文件
};

/**
 * 纯 C++ 构造一个 CRI CPK 容器（不调用任何外部工具）。
 * 只写必要的头 UTF 表 + TOC UTF 表，文件数据压缩方式 = 裸存（compression=0），
 * CPKLoader 可直接读取。已对照 YACpkTool 产物逐字段验证。
 */
bool writeCpk(const QVector<Entry>& entries, const QString& outPath, QString* err);

}  // namespace CpkWrite
}  // namespace nsc
