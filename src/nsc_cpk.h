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
  QString stagingPath;      ///< staging 输出目录（MO2 实例域，非游戏根）
  QStringList errors;       ///< 非致命错误
  bool ok = false;
};

/**
 * 执行编译。
 * basePath: MO2 实例根（含 mods/ profiles/，对 NSC 游戏即 <MO2>/NARUTO X BORUTO）
 * profile:  当前 profile 名
 * stagingRoot: MO2 实例内的编译输出根（<instance>/_nsc_staging），
 *              绝不写游戏物理根；产物经 VFS 覆盖层注入。
 * backupRoot: 备份/工作根
 * gameRoot:   游戏物理根；gfx 产物按 2.0.1.1 写 data/ui/flash/OTHER，
 *             为空时只记 error、不写 staging 冒充。
 */
Result compile(const QString& basePath, const QString& profile,
               const QString& stagingRoot, const QString& backupRoot,
               const QString& gameRoot);

/// ConvertToFile 式整表重建（纯函数式：base + frag -> out）。
/// 供 compile() 与离线 golden test 共用；返回并入的记录数，失败返回 -1。
int rebuildTableFile(const QString& basePath, const QString& fragPath,
                     const QString& outPath, QString* err);

/// 探测一张表里的字符串字段数（供 golden test 校验探测阈值未回退）。
int probeStringFieldCount(const QString& tablePath);

/// 追加一个 characode 到 4 字节内联码表（幂等）。成功返回 true。
bool mergeCharacodeFile(const QString& basePath, const QString& code,
                        const QString& outPath, QString* err);

/// 从选人表找一个空位；page[0,7]、slot[1,24]，只数 CostumeIndex==0
/// 的主角记录（同角色其它服装共享同一 slot）。成功返回 true。
bool nextSelectSlot(const QString& tablePath, int& page, int& slot);

/// 写 8 字节 .cpk.info（DWORD0=priority、DWORD1=1），写后回读校验。
bool writeCpkInfo(const QString& cpkPath, int priority, QString* err);

/// 把 staging/base_game 的产物发布到游戏根 moddingapi/mods/base_game。
/// 用户要求：ModdingAPI 产物直接放游戏根，不进 MO2 overwrite 覆盖层。
bool publishStagingToGameRoot(const QString& gameRoot,
                              const QString& stagingRoot, QStringList* errors);

/// 找到官方基表目录（NSC 2.0.1.1 toolchain）。找不到返回空串。
QString findToolchain(const QString& basePath);

/// 找到 YACpkTool.exe（随 toolchain 分发）。找不到返回空串。
QString findYacCpkTool(const QString& basePath);

}  // namespace Cpk
}  // namespace nsc
