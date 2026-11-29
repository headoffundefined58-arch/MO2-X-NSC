#pragma once

#include <QString>
#include <QWidget>

namespace MOBase
{
class IOrganizer;
}

class QHBoxLayout;
class QLabel;
class QScrollArea;
class QTimer;

/// 主窗口顶部常驻横条：把「已启用模组」的封面（mod_icon.png / thumbnail.png）
/// 与作者预留信息（mod_config.ini）以横向卡片列出，位置在主工具栏下方。
/// 固定区域，不做可拖拽的自定义布局，由「视图」菜单里的开关控制显隐。
class NscGalleryPanel : public QWidget
{
  Q_OBJECT

public:
  explicit NscGalleryPanel(MOBase::IOrganizer* organizer, QWidget* parent = nullptr);

  /// 卡片数量（refresh 后有效）。
  int cardCount() const { return m_cards; }

public slots:
  void refresh();

private:
  void tick();
  QString modsDir() const;
  QString modlistPath() const;
  QString cacheRoot() const;

  MOBase::IOrganizer* m_organizer;
  QScrollArea* m_scroll = nullptr;
  QHBoxLayout* m_row = nullptr;
  QLabel* m_summary = nullptr;
  QTimer* m_timer = nullptr;
  QString m_lastStamp;
  int m_cards = 0;
};
