#pragma once

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QGridLayout;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QScrollArea;
class QTimer;

namespace MOBase {
class IOrganizer;
}

/// MO2 右侧停靠的 NSC 画廊面板（仅 NSC / NS4 游戏实例启用）。
/// 左：已启用模组列表 + 模组介绍/封面；右：编辑器同款忍者头像网格，
/// 选中模组时高亮对应头像，并在头像下方显示忍者代码。
class NscRightPanel : public QWidget
{
  Q_OBJECT

public:
  explicit NscRightPanel(MOBase::IOrganizer* organizer, QWidget* parent = nullptr);

public slots:
  void refresh();

private slots:
  void onModSelected(QListWidgetItem* current, QListWidgetItem* previous);
  void tick();

private:
  QString modsDir() const;
  QString modlistPath() const;
  QString cacheRoot() const;
  QStringList enabledMods(const QString& path) const;
  void buildAvatarGrid();
  QSet<QString> codesForMod(const QString& modDir);
  void highlight(const QSet<QString>& codes);
  void showModInfo(const QString& modName);
  QString coverInCache(const QString& cacheDir) const;
  static QString sanitizeKey(const QString& s);

  MOBase::IOrganizer* m_organizer = nullptr;
  QListWidget* m_list = nullptr;
  QLabel* m_summary = nullptr;
  QLabel* m_cover = nullptr;
  QLabel* m_desc = nullptr;
  QScrollArea* m_avatarScroll = nullptr;
  QGridLayout* m_grid = nullptr;
  QMap<QString, QWidget*> m_avatarCells;
  QSet<QString> m_allCodes;
  QMap<QString, QSet<QString>> m_modCodes;
  QString m_lastStamp;
  QTimer* m_timer = nullptr;
};
