#pragma once

#include "iplugin.h"
#include "iplugintool.h"
#include "imoinfo.h"
#include "iplugingame.h"

#include <QIcon>
#include <QObject>
#include <QString>

class QMainWindow;
class QShortcut;
class QDialog;
class QWidget;

namespace nsc {
class NscRosterEditor;
}

/// MO2「工具」下拉菜单里的角色名单编辑器（唯一入口）。
/// 实现 IPluginTool，因此出现在 MO2 工具栏「工具」菜单，点击即打开。
/// 不注册任何快捷键。只服务 NSC / NS4 两款游戏。
class NscRosterPlugin : public MOBase::IPluginTool
{
  Q_OBJECT
  Q_INTERFACES(MOBase::IPlugin MOBase::IPluginTool)
  Q_PLUGIN_METADATA(IID "com.tannin.ModOrganizer.Plugin/2.0" FILE "nsc_roster.json")

public:
  explicit NscRosterPlugin(QObject* parent = nullptr);

  // --- IPlugin ---
  bool init(MOBase::IOrganizer* organizer) override;
  QString name() const override;
  QString author() const override;
  QString description() const override;
  MOBase::VersionInfo version() const override;
  QList<MOBase::PluginSetting> settings() const override;
  /// 只在 NSC / NS4 实例启用；其他游戏下 MO2 会把本插件标为不适用，
  /// 工具菜单里不出现。
  std::vector<std::shared_ptr<const MOBase::IPluginRequirement>>
  requirements() const override;

  // --- IPluginTool（出现在 MO2「工具」菜单） ---
  QString displayName() const override;
  QString tooltip() const override;
  QIcon icon() const override;
  void display() const override;
  void setParentWidget(QWidget* widget) override;

private:
  QString gameShort() const;
  void toggleEditor() const;

  MOBase::IOrganizer* m_organizer = nullptr;
  mutable nsc::NscRosterEditor* m_editor = nullptr;
  QWidget* m_parentWidget = nullptr;
};
