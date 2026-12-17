#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QPair>
#include <QSet>
#include <QString>

namespace nsc {
namespace Roster {

/// 一条选人名单记录（编辑器展示用）。
/// 原版记录的 modDir/iniPath 为空、只读；ADD 记录带归属，可拖拽并写回 ini。
struct Entry {
  QByteArray code;      ///< CSP_code，如 kush00
  int page = -1;
  int slot = -1;
  int costume = 0;
  QString modDir;       ///< ADD 记录所属模组根目录；原版为空
  QString iniPath;      ///< 显式分配写回的 ini；原版为空
  QString modIcon;      ///< mod_config.ini 同级的 mod_icon.png（原版编辑器头像来源）
  bool isAdd() const { return !modDir.isEmpty(); }
};

/// 原版选人表的一行：一个 CSP_code 在某页某格的某个时装序号。
struct VanillaRow {
  QByteArray code;
  int page = -1;
  int slot = -1;
  int costume = 0;
};

/// 从内嵌的完整 NSC/NS4 原版 characterSelectParam_vanilla.xfbin 读所有行，
/// 供编辑器按原版顺序显示 0..7 页的头像、角色码与时装列表。
QList<VanillaRow> vanillaRows(const QString& game);

/// 一个 CSP_code 的显式分配（来自 ini 的 [code] section）。
/// page/slot/costume = -1 表示该字段未在 ini 中显式给出。
struct Assign {
  int page = -1;
  int slot = -1;
  int costume = -1;
};

/// 读一个 mod 根目录内所有 character_config.ini / model_config.ini 的显式分配。
/// 键 = CSP_code（统一小写）。只有 [ModManager] EnableRosterChange=true 的 ini 才认。
QMap<QByteArray, Assign> readAssignments(const QString& modDir, const QString& game);

/// 该 ini 是否启用了显式 roster 分配。
bool rosterChangeEnabled(const QString& iniPath);

/// 读注册 ini [ModManager] Characode（时装模组必填，指向被加时装的原版角色）。
QString modCharacode(const QString& iniPath);

/// 把显式分配写回一个 ini：设 [ModManager] EnableRosterChange=true，
/// 并对每个 code 写 [code] Page/Slot/Costume。
/// 按 game 选主字段：NSC 写 Page/Slot，NS4 写 Page_NS4/Slot_NS4；
/// 同时镜像写另一组，保证两套工具链都能读。保留 ini 其它行与段落。
bool writeAssignments(const QString& iniPath,
                      const QList<QPair<QByteArray, Assign>>& items,
                      const QString& game, QString* err);

/// 原版忍者加时装（model_config.ini）的坐标写回：官方 SaveRoster 对时装写
/// [ModManager] 段 Page/Slot/Costume + EnableRosterChange=true（不是 [code] 段）。
bool writeCostumeAssignment(const QString& iniPath, const Assign& a, QString* err);

/// 清除一个 ini 的显式分配（EnableRosterChange=false + 删除 [code] 段）。
bool clearAssignments(const QString& iniPath, QString* err);

/// 枚举当前启用 ADD 模组的 CSP 记录（编辑器展示用）。
/// 只列 ADD（不列原版）：每个启用的 kind=add 模组，找其注册 ini 与 CSP 碎片，
/// 读出所有 CSP_code 及其 page/slot/costume（显式值优先）。
QList<Entry> listAddEntries(const QString& modsPath, const QString& modlistFile,
                            const QString& game);

/// 找 mod 下的注册 ini（character_config.ini 优先，其次 model_config.ini），
/// 返回 ini 所在目录（= characode 目录，其 data/ui/max/select 下有 CSP 碎片）。
QStringList configDirsOf(const QString& modDir);

/// 供编译器调用：frag 是 <cfgDir>/data（或 data.nsc_shadowed），
/// 反推 cfgDir 的注册 ini，读该角色（costume 0 的第一条 CSP_code）的显式 Page/Slot。
/// 只有 EnableRosterChange=true 且 Page>=0、Slot>0 才算有效。找到返回 true。
bool explicitSlotForFrag(const QString& frag, int& page, int& slot);

/// 读工具链工作基准表 ParamFiles/<game>/characterSelectParam.xfbin 的全部记录。
/// 与官方 SaveRoster 的 CharacterFullList 同源：编辑器把整表读进来，拖放后整表写回。
QList<VanillaRow> readBaseTable(const QString& basePath, const QString& game, QString* err = nullptr);

/// 把整表写回工具链工作基准表（只改每条记录的 page/slot/costume 三个 int，
/// 保持 XFBIN 其余字节与节点长度不变，等价于官方 SaveFileAs）。
bool writeBaseTable(const QString& basePath, const QString& game,
                    const QList<VanillaRow>& rows, QString* err = nullptr);

/// 还原工具链工作基准表：从 ParamFiles/<game>/characterSelectParam_vanilla.xfbin
/// 复制回 characterSelectParam.xfbin（官方 RestoreRoster 第一步）。
bool restoreBaseTable(const QString& basePath, const QString& game, QString* err = nullptr);

/// 还原初始表：把每个启用 ADD 模组 ini 里被编辑器写脏的 Page/Slot/Costume
/// 恢复成模组作者打包在 CSP 碎片(characterSelectParam.xfbin)里的原始坐标。
/// 同时把基准表恢复成 vanilla。返回处理的 ini 数量，err 汇总失败项。
int restoreInitialTable(const QString& basePath, const QString& modsPath,
                        const QString& modlistFile, const QString& game,
                        QStringList* errs);

/// 返回原版已占用的所有 (page,costume0 slot)：工具链表 + 内嵌的完整 NSC 表。
/// 工具链 NSC 表缺 9nns00(P7/S12)，只靠它会把 ADD 分到原版角色头上。
/// 供编辑器给 ADD 分配空槽/校验拖拽时避让——绝不沿用 ADD 碎片写死的位置。
QSet<QPair<int, int>> vanillaOccupiedSlots(const QString& basePath,
                                            const QString& game = QString());

/// 在 0..pages-1 页 × slot 1..24 中找第一个未被原版占用、且未被 used 占用的
/// 空 (page,slot)。slot 从 1 开始、跳过 lastSlot（最后一格，用户已知冲突）。
/// 成功写入 page/slot 并返回 true。
bool findFreeSlot(const QSet<QPair<int, int>>& occupied,
                  const QSet<QPair<int, int>>& used,
                  int pages, int lastSlot, int& page, int& slot);

// ============================================================================
// 招式绑时装（Moveset-on-Costume）
// ----------------------------------------------------------------------------
// 把 ADD 忍者招式包的招式（PSP 里的默认忍术/奥义 code）绑定到原版角色的某个
// 时装槽：生成标准时装模组写到 modsPath，由编译链按作者原生逻辑并入。
// 不新建忍者槽 —— 原版角色 280 槽不变，多出来的是时装。
// ============================================================================

/// 一条 PSP（playerSettingParam）记录：一条"招式/形态"。
struct PspEntry {
  QByteArray code;          ///< PSP_code（+0x10 相对指针）
  int pspId = -1;           ///< +0x00
  int characodeId = -1;     ///< +0x04 CharacodeID（属于哪个角色）
  int costumeId = -1;       ///< +0x08? 见实现；-1 表示无
  int mainPspId = -1;       ///< +0x34 主招式集（-1=独立）
  int refCharacodeId = -1;  ///< +0x38
  QByteArray jutsu1;        ///< +0x20 相对指针指向的默认忍术 code
  QByteArray jutsu2;        ///< +0x28 相对指针指向的默认奥义 code
  int recordOffset = -1;    ///< 记录在文件内的字节偏移（供改写）
};

/// 读一张 playerSettingParam.bin.xfbin 的所有 PSP 条目。
QList<PspEntry> readPspTable(const QString& path, QString* err = nullptr);

/// 一个可用的绑定目标：原版角色的一条 PSP + 其角色名（来自 message 表，可能为空）。
struct CostumeTarget {
  QByteArray characode;     ///< 原版 code，如 2kks（卡卡西）
  int characodeId = -1;     ///< 该 code 在 characode 表的 ID
  int costumeId = 0;        ///< 目标时装槽（0=主角本体，>0=时装）
  QByteArray name;          ///< 角色显示名（UTF-8，查不到为空）
};

/// 枚举可作为绑定目标的"原版角色 + 时装槽"。
/// 从工具链基表 characode.bin.xfbin + playerSettingParam 建立 code↔ID↔名字映射。
QList<CostumeTarget> listCostumeTargets(const QString& basePath, const QString& game,
                                        QString* err = nullptr);

/// 绑定结果。
struct BindResult {
  QString modDir;           ///< 生成的模组目录（modsPath 下）
  QString modName;          ///< 模组目录名
  QStringList messages;     ///< 过程说明
  QStringList errors;
  bool ok = false;
};

/// 把 sourceModDir（ADD 忍者招式包）的招式绑定到 target 的原版角色时装。
/// 生成一个标准时装模组写入 modsPath，并加到 modlist.txt（启用）。
/// sourceCharacode: 源招式包对应的角色 code（用于按角色名匹配；为空则用模组名推断）。
BindResult bindMovesetToCostume(const QString& modsPath, const QString& modlistFile,
                                const QString& sourceModDir,
                                const QString& sourceCharacode,
                                const CostumeTarget& target,
                                const QString& game);

}  // namespace Roster
}  // namespace nsc
