#pragma once

#include "iplugin.h"
#include "imoinfo.h"

#include <QObject>
#include <QString>

class QMainWindow;
class QShortcut;
class QDialog;

namespace nsc {
class NscRosterEditor;
}

/// MO2 内置角色名单编辑器插件：F3 打开拖拽编辑器。
/// 只对 NSC / NS4 实例生效；其它游戏实例 init 后不挂快捷键、不弹窗。
class NscRosterPlugin : public QObject, public MOBase::IPlugin
{
  Q_OBJECT
  Q_INTERFACES(MOBase::IPlugin)
  Q_PLUGIN_METADATA(IID "com.tannin.ModOrganizer.Plugin/2.0" FILE "nsc_roster.json")

public:
  explicit NscRosterPlugin(QObject* parent = nullptr);

  bool init(MOBase::IOrganizer* organizer) override;
  QString name() const override;
  QString author() const override;
  QString description() const override;
  MOBase::VersionInfo version() const override;
  QList<MOBase::PluginSetting> settings() const override;

private:
  QString gameShort() const;
  void toggleEditor();

  MOBase::IOrganizer* m_organizer = nullptr;
  nsc::NscRosterEditor* m_editor = nullptr;
};

Q_DECLARE_METATYPE(nsc::NscRosterEditor*)
