#pragma once

#include <QString>
#include <QWidget>

namespace MOBase
{
class IOrganizer;
}

class QLabel;
class QScrollArea;
class QTimer;
class QVBoxLayout;

/// 右侧常驻面板：像 NSC Mod Manager 那样，把「启用模组」的封面
/// （mod_icon.png / thumbnail.png）与作者预留信息（mod_config.ini / meta.ini）
/// 以卡片形式列出来。挂在 MO2 主窗口的右侧 dock 区。
class NscGalleryPanel : public QWidget
{
  Q_OBJECT

public:
  explicit NscGalleryPanel(MOBase::IOrganizer* organizer, QWidget* parent = nullptr);

  /// 卡片数量（刷新后有效），给插件做日志/自检用。
  int cardCount() const { return m_cards; }

public slots:
  void refresh();

private:
  void tick();
  QString modsDir() const;
  QString modlistPath() const;

  MOBase::IOrganizer* m_organizer;
  QScrollArea* m_scroll = nullptr;
  QVBoxLayout* m_list = nullptr;
  QLabel* m_summary = nullptr;
  QTimer* m_timer = nullptr;
  QString m_lastStamp;
  int m_cards = 0;
};
