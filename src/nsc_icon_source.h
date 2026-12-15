#pragma once

#include <QByteArray>
#include <QDir>
#include <QMap>
#include <QString>

namespace nsc {
namespace IconSource {

/// 从 MO2 模组目录提取角色的真实头像（来自模组资产 charicon XFBIN，
/// 不是 mod_icon.png —— 后者只是 NSC 管理器的模组信息图）。
///
/// 解密：NSC 的 XFBIN 用 xorshift128 流密码加密，seed = 文件头 16 字节
/// 与固定明文头 (NUCC 00000079 00000000 00000000) 的异或。
/// 明文 XFBIN 内嵌完整 PNG（从 \x89PNG 到 IEND+8）。
class IconSource
{
public:
  explicit IconSource(const QString& modsRoot);

  /// 返回某模组某 CSP_code 的头像 PNG 字节；找不到返回空。
  /// code 用于取 characterSelectParam / player_icon 的 costume 顺序。
  QByteArray iconPng(const QString& modDir, const QByteArray& code);

  /// 模组级主头像（取 charicon_p 里第一个可用 PNG），作为兜底。
  QByteArray modPrimaryPng(const QString& modDir);

private:
  QString m_modsRoot;
  QMap<QString, QByteArray> m_cache;      ///< modDir|code -> png
  QMap<QString, QByteArray> m_primary;    ///< modDir -> png

  static QByteArray decodeXfbin(const QByteArray& raw);
  static QByteArray firstPng(const QByteArray& xfbinPlain);
  static QMap<int, QByteArray> iconIdsByCostume(const QByteArray& playerIconPlain);
  static QByteArray readFile(const QString& path);
};

}  // namespace IconSource
}  // namespace nsc
