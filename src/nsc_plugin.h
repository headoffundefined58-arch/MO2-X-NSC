#pragma once

#include "iplugin.h"
#include "iplugininstaller.h"
#include "iplugininstallercustom.h"
#include "imoinfo.h"
#include "imodinterface.h"
#include "iplugingame.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <set>
#include <memory>

class QMainWindow;
class QTimer;

namespace MOBase {
class IModInterface;
}

/**
 * NSC Installer & Compiler — 纯 C++ 的 MO2 插件（MO2 C++ SDK / uibase v2.5.2）。
 *
 * 职责（独立于 Python 插件框架）：
 *  1. 安装：通过 IPluginInstallerCustom 认领 .nsc/.ensc/.uns/.unse/.nus4，
 *     在 install() 里创建 MO2 mod，用原生 7z.dll 解包 + 布局归一化（零 Python）。
 *  2. 启动前准备：在 onAboutToRun 里调用 MO2 根目录的 NscCompiler.exe
 *     完成 NSC/NS4 原生编译（编译失败则阻止游戏启动）。
 *  3. 界面：替换 MO2 右侧「内容」标签页为编辑器表单顺序的忍者头像列表；
 *     nsc_mod.json 同名文件冲突白名单；界面语言与 MO2 同步。
 *
 * 隔离：仅对 NSC / NS4 游戏实例生效，不影响其他游戏的 MOD 管理。
 */
// 注意：只继承 IPluginInstallerCustom，不要再写 public QObject。因为
// IPluginInstallerCustom 自身已经 public 继承 QObject（见 uibase iplugininstallercustom.h），
// 重复写 QObject 会形成菱形继承，导致 moc 生成的 static_cast<QObject*> 二义（C2594）。
// Q_OBJECT 通过接口间接继承 QObject 仍可正常工作。
class NscInstaller : public MOBase::IPluginInstallerCustom
{
  Q_OBJECT
  Q_INTERFACES(MOBase::IPlugin MOBase::IPluginInstaller MOBase::IPluginInstallerCustom)
  Q_PLUGIN_METADATA(IID "com.tannin.ModOrganizer.Plugin/2.0" FILE "nsc_plugin.json")

public:
  explicit NscInstaller(QObject* parent = nullptr);

  // --- IPlugin ---
  bool init(MOBase::IOrganizer* organizer) override;
  QString name() const override;
  QString localizedName() const override { return name(); }
  QString author() const override;
  QString description() const override;
  MOBase::VersionInfo version() const override;
  QList<MOBase::PluginSetting> settings() const override;

  // --- IPluginInstaller ---
  unsigned int priority() const override;
  bool isManualInstaller() const override { return false; }
  bool isArchiveSupported(std::shared_ptr<const MOBase::IFileTree> tree) const override;
  bool isArchiveSupported(const QString& archiveName) const override;
  std::set<QString> supportedExtensions() const override;

  // --- IPluginInstallerCustom ---
  MOBase::IPluginInstaller::EInstallResult install(MOBase::GuessedValue<QString>& modName,
                                                   QString gameName,
                                                   const QString& archiveName,
                                                   const QString& version,
                                                   int nexusID) override;

  // 安装流程结束（无论哪个安装器干的活）——这是「装完即编译」的可靠挂点。
  void onInstallationEnd(MOBase::IPluginInstaller::EInstallResult result,
                         MOBase::IModInterface* newMod) override;

private:
  MOBase::IOrganizer* m_Organizer;
  // 认领 NSC（Storm Connections）与 NS4（Ultimate Ninja STORM 4）两类实例。
  bool isSupportedGame() const;
  // 返回游戏短名 "NSC" / "NS4"。
  QString gameShort() const;
  // 启动前准备：调用 MO2 程序根的 NscCompiler.exe（反射 NSC 原生编译）。
  // 返回 false 表示编译失败，应阻止游戏启动。
  bool runCompileBeforeRun();
  /// 启动确认：列出已启用且需编译的 ADD；是→编译后启动，否→不编译直接启动。
  /// “记住该选项”仅本次 MO2 会话有效，重启 MO2 后重新询问。
  bool confirmAndCompile();
  /// 游戏根路径（managedGame()->gameDirectory()），失败返回空串。
  QString gameRootPath() const;
  /// 备份根（布局归一化时冲突文件挪这里，不硬删）。
  QString layoutBackupRoot() const;
  /// 把单个 mod 目录就地解包+布局归一化（纯 C++ 7z 解包）。
  /// 返回 false 表示归档解不开。
  bool unpackMod(const QString& archiveName, const QString& modDir);
  /// 安装后/启动前的最后一步：展平 Resources/Files/data 资源链并解密加密 NUCC。
  void preparePayload(const QString& modDir, const QString& label);
  /// 在右侧标签栏创建/维护插件自己的「内容」页（仅 NSC / NS4），
  /// 挂钩左侧模组列表并驱动头像高亮与双击滚动。
  void attachContentsPanel(QMainWindow* window);
  /// 内容页几何同步 + 保持面板在最上层。
  void syncContentsOverlay();
  /// 每次 MO2 刷新 / 模组变更后自动补齐 nsc_mod.json（幂等，不覆盖已有）。
  void ensureDescriptorsNow();
  static void logLine(const QString& message);

  bool eventFilter(QObject* obj, QEvent* event) override;

  QTimer* m_descTimer = nullptr;
  QPointer<QMainWindow> m_mainWindow;
  QPointer<QWidget> m_contentsHost;
  QPointer<QWidget> m_contentsPanel;
};
