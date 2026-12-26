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

/// 画廊缓存根目录：<MO2 程序目录>/plugins/nsc_gallery_cache。
QString galleryCacheRoot();

/// 模组浅层（最多 3 层，跳过数据目录）的展示图片：*.png / *.jpg / *.jpeg。
/// 返回完整路径，按目录顺序排序；只收集展示图，不碰游戏数据目录。
QStringList shallowGalleryImages(const QString& modDir);

/// 把模组的展示资产（介绍 ini/json + *.png/*.jpg/*.jpeg）移入画廊缓存目录。
/// 安装时调用，幂等。图片保持原名，移动不改名、不生成 thumbnail.png。
/// 从不处理 nsc_mod.json（加载判据）。cache 目录名与模组目录名同步（sanitize 后）。
/// 返回人类可读动作描述。
QStringList harvestGalleryAssets(const QString& modDir);

/// 每次 MO2 刷新后为所有已安装模组补齐 nsc_mod.json（按用户指定模板）。
/// 只给缺失或 JSON 损坏的模组打上；已有合法描述符绝不覆盖（保留 kind=add 等）。
/// 跳过 _separator 分隔文件夹与空文件夹。返回新建/修复的数量。
int ensureNscModJsonAll(const QString& modsDir);

/// 文件夹同步：cache 下每个已安装模组一个同名文件夹（空的也建）；
/// 模组已卸载的空文件夹删除；非空孤儿按介绍归属尝试改名，迁不了的保留不删。
/// 供画廊 refresh 调用。返回人类可读动作描述。
QStringList syncGalleryCacheFolders(const QString& modsDir);

}  // namespace nsc
