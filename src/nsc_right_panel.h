#pragma once

#include <QFont>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QGridLayout;
class QHBoxLayout;
class QLabel;
class QScrollArea;
class QTimer;

namespace MOBase {
class IOrganizer;
}

/// 替换 MO2 右侧「内容」标签页的 NSC 面板（仅 NSC / NS4 游戏实例启用）。
/// 上半部：编辑器同款忍者头像网格，头像下方显示忍者代码；
/// 下半部：原 nsc_gallery 的横向卡片（封面 + 全称 + 作者/版本 + 介绍）。
/// MO2 左侧模组列表选中时，对应头像高亮、对应卡片高亮。
class NscRightPanel : public QWidget
{
  Q_OBJECT

public:
  explicit NscRightPanel(MOBase::IOrganizer* organizer, QWidget* parent = nullptr);

public slots:
  void refresh();
  /// MO2 模组列表选中变化，传入模组文件夹名（内部名）。
  void selectMod(const QString& modName);

private slots:
  void tick();

private:
  QString modsDir() const;
  QString modlistPath() const;
  QString cacheRoot() const;
  QStringList enabledMods(const QString& path) const;
  void buildAvatarGrid();
  void buildCards();
  QSet<QString> codesForMod(const QString& modDir);
  void highlight(const QSet<QString>& codes);
  QString coverInCache(const QString& cacheDir) const;
  static QString sanitizeKey(const QString& s);
  static QString elideText(const QString& text, int maxChars, const QFont& font);

  MOBase::IOrganizer* m_organizer = nullptr;
  QScrollArea* m_avatarScroll = nullptr;
  QGridLayout* m_grid = nullptr;
  QScrollArea* m_cardScroll = nullptr;
  QHBoxLayout* m_cardRow = nullptr;
  QLabel* m_summary = nullptr;
  QMap<QString, QWidget*> m_avatarCells;
  QMap<QString, QWidget*> m_cardCells;
  QSet<QString> m_allCodes;
  QMap<QString, QSet<QString>> m_modCodes;
  QString m_currentMod;
  QString m_lastStamp;
  QTimer* m_timer = nullptr;
};
