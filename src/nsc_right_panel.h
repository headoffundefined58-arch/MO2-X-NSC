#pragma once

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QAbstractItemView;
class QGridLayout;
class QLabel;
class QScrollArea;
class QTimer;

namespace MOBase {
class IOrganizer;
}

/// 替换 MO2 右侧「内容」页的 NSC 时装列表（仅 NSC / NS4 实例启用）。
/// 完整列出 NSC 管理器编辑器表单（:/nsc/vanilla/NSC.xfbin / NS4.xfbin）
/// 的原版时装与已启用模组的 ADD / 替换时装，顺序与编辑器表单一致；
/// 左侧选中模组 → 右侧滚动定位到对应忍者时装并高亮；
/// 点击右侧头像 → 左侧模组列表滚动定位到对应模组。
class NscRightPanel : public QWidget
{
  Q_OBJECT

public:
  explicit NscRightPanel(MOBase::IOrganizer* organizer, const QString& game,
                         QAbstractItemView* modView = nullptr,
                         QWidget* parent = nullptr);

public slots:
  void refresh();
  void selectMod(const QString& modName);

private slots:
  void tick();

protected:
  bool eventFilter(QObject* obj, QEvent* event) override;

private:
  QString modsDir() const;
  QString modlistPath() const;
  QStringList enabledMods(const QString& path) const;
  void buildRoster();
  QSet<QString> codesForMod(const QString& modDir);
  void highlight(const QSet<QString>& codes);
  void scrollToRow(const QString& key);
  void selectCodeInModList(const QString& code);
  static QString sanitizeKey(const QString& s);
  static QString elideText(const QString& text, int maxChars, const QFont& font);

  MOBase::IOrganizer* m_organizer = nullptr;
  QString m_game;
  QAbstractItemView* m_modView = nullptr;
  QScrollArea* m_scroll = nullptr;
  QGridLayout* m_grid = nullptr;
  QLabel* m_summary = nullptr;
  QMap<QString, QWidget*> m_cells;
  QMap<QString, QString> m_cellCodes;
  QStringList m_rowOrder;
  QMap<QString, QStringList> m_codeMods;
  QSet<QString> m_allCodes;
  QSet<QString> m_activeCodes;
  QString m_currentMod;
  QString m_lastStamp;
  QTimer* m_timer = nullptr;
};
