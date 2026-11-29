#pragma once

#include "imoinfo.h"
#include "iplugin.h"

#include <QObject>
#include <QString>

class QCheckBox;
class QDockWidget;
class QMainWindow;
class NscGalleryPanel;

/// 普通插件（不是 IPluginTool）：不会出现在「工具」菜单里，只在
/// 「设置 → 插件」列表里显示名称/作者/版本/描述。
/// 界面是一块固定横条，挂在主窗口最底部，由底部状态栏里的复选框控制显隐
/// （不做可拖拽的自定义布局）。
class NscGalleryPlugin : public QObject, public MOBase::IPlugin
{
  Q_OBJECT
  Q_INTERFACES(MOBase::IPlugin)
  Q_PLUGIN_METADATA(IID "com.tannin.ModOrganizer.Plugin/2.0" FILE "nsc_gallery.json")

public:
  explicit NscGalleryPlugin(QObject* parent = nullptr);

  // --- IPlugin ---
  bool init(MOBase::IOrganizer* organizer) override;
  QString name() const override;
  QString author() const override;
  QString description() const override;
  MOBase::VersionInfo version() const override;
  QList<MOBase::PluginSetting> settings() const override;

private:
  void attachToMainWindow(QMainWindow* window);
  void addStatusToggle(QMainWindow* window);

  MOBase::IOrganizer* m_Organizer = nullptr;
  QDockWidget* m_dock = nullptr;
  NscGalleryPanel* m_panel = nullptr;
  QCheckBox* m_toggle = nullptr;
};
