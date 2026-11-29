#pragma once

#include <QString>
#include <QStringList>

namespace nsc {

/// 一个 NSC 模组作者留下的元数据（来自 mod_config.ini 的 [ModManager] 段）。
struct ModInfo {
  QString name;
  QString description;
  QString author;
  QString lastUpdate;
  QString version;
  QString game;
  bool enable = true;
  bool valid() const { return !name.isEmpty() || !author.isEmpty() || !description.isEmpty(); }
};

/// 从 modDir 读取 NSC 元数据。config 可能在 mod 根，也可能在浅层头文件夹里。
/// 找到返回 true，out 填充；否则 false。
bool readModInfo(const QString& modDir, ModInfo& out);

/// 把 ModInfo 写进 MO2 的 meta.ini（version / notes / nexusDescription）。
/// notes 用「作者 / 更新 / 描述」三行，\\n 转义，MO2 属性面板可见。
/// 返回是否实际改动。
bool writeMo2Meta(const QString& modDir, const ModInfo& info);

/// 把 mod_icon.png（根或浅层头文件夹）复制为 MO2 缩略图 thumbnail.png。
/// 返回是否实际复制。
bool ensureThumbnail(const QString& modDir);

/// 组合：读配置 → 写 meta.ini → 生成缩略图。返回人类可读的动作描述（供日志）。
QStringList applyMetadata(const QString& modDir);

}  // namespace nsc
