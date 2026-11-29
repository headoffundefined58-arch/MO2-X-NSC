#pragma once

#include "iplugin.h"
#include "iplugintool.h"
#include "imoinfo.h"

#include <QObject>
#include <QString>
#include <QIcon>

class QWidget;

/// MO2 工具栏工具：右上角按钮 -> 弹出「NSC 模组画廊」，
/// 网格展示每个启用模组的封面（mod_icon.png / thumbnail.png）与
/// 作者预留信息（mod_config.ini / meta.ini）。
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
  MOBase::IOrganizer* m_Organizer;
  QWidget* m_parentWidget;
};
