#pragma once

#include <QString>
#include <QStringList>

namespace nsc {
namespace Cpk {

/**
 * 启动前的「共用名单表 + CPK」编译器 —— 纯 C++，零 Python。
 *
 * 背景：原版忍者靠散铺资源即可生效；ADD 型新增忍者（新 characode）必须
 * 注册进全局名单表，否则游戏不认识这个角色。NSC 管理器的做法是启动前
 * 把所有启用模组的碎片合并进一份共用名单表，打成 param_files.cpk 让
 * moddingapi 的 CPKLoader 挂载。本模块把这套流程做进插件，MO2 启动游戏前
 * 自动执行，完全脱离 NSC 管理器。
 *
 * 启用/禁用即写名单：每次从官方基表重建，只合并当前启用的 ADD 模组；
 * 禁用某模组 => 它的忍者自然从名单表消失（幂等，无残留）。
 */
struct Result {
  int addMods = 0;          ///< 检测到的启用 ADD 模组数
  int fragmentsMerged = 0;  ///< 合并进名单表的碎片数
  int recordsAdded = 0;     ///< 新增记录数
  int tablesStaged = 0;     ///< 打进 CPK 的表数
  int assetsScattered = 0;  ///< 散铺的资源文件数
  QString cpkPath;          ///< 生成的 CPK 路径
  QStringList errors;       ///< 非致命错误
  bool ok = false;
};

/**
 * 执行编译。
 * basePath: MO2 实例根（含 mods/ profiles/，对 NSC 游戏即 <MO2>/NARUTO X BORUTO）
 * profile:  当前 profile 名
 * gameRoot: 游戏物理根（含 data_win32 / moddingapi）
 * backupRoot: 备份/工作根
 */
Result compile(const QString& basePath, const QString& profile,
               const QString& gameRoot, const QString& backupRoot);

/// 找到官方基表目录（NSC 2.0.1.1 toolchain）。找不到返回空串。
QString findToolchain(const QString& basePath);

/// 找到 YACpkTool.exe（随 toolchain 分发）。找不到返回空串。
QString findYacCpkTool(const QString& basePath);

}  // namespace Cpk
}  // namespace nsc
