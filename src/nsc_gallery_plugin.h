#pragma once

#include "imoinfo.h"
#include "iplugin.h"
#include "iplugintool.h"

#include <QIcon>
#include <QObject>
#include <QString>

class QDockWidget;
class QMainWindow;
class QWidget;
class NscGalleryPanel;

/// MO2 工具插件：把「NSC 模组画廊」作为常驻面板嵌进主窗口右侧 dock 区，
/// 展示已启用模组的封面（mod_icon.png / thumbnail.png）与
/// 作者预留信息（mod_config.ini / meta.ini）；工具栏按钮用于显示/隐藏该面板。
class NscGalleryPlugin : public MOBase::IPluginTool
{
  Q_OBJECT
  Q_INTERFACES(MOBase::IPlugin MOBase::IPluginTool)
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

  // --- IPluginTool ---
  QString displayName() const override;
  QString tooltip() const override;
  QIcon icon() const override;
  void setParentWidget(QWidget* widget) override { m_parentWidget = widget; }
  void display() const override;

private:
  void attachToMainWindow(QMainWindow* window);
  void ensurePanel();

  MOBase::IOrganizer* m_Organizer;
  QWidget* m_parentWidget;
  QDockWidget* m_dock = nullptr;
  NscGalleryPanel* m_panel = nullptr;
};
