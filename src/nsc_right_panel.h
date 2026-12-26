#pragma once

#include <QFont>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QGridLayout;
class QLabel;
class QScrollArea;
class QTimer;

namespace MOBase {
class IOrganizer;
}

/// 替换 MO2 右侧「内容」页的 NSC 时装列表（仅 NSC / NS4 实例启用）。
/// 顺序完全按 NSC 管理器编辑器表单（:/nsc/vanilla/NSC.xfbin / NS4.xfbin）；
/// 启用模组的 ADD 时装与替换时装都按对应 CSP_code 落在表单里；
/// MO2 左侧选中模组时，对应忍者时装头像高亮。
class NscRightPanel : public QWidget
{
  Q_OBJECT

public:
  explicit NscRightPanel(MOBase::IOrganizer* organizer, const QString& game,
                         QWidget* parent = nullptr);

public slots:
  void refresh();
  /// MO2 模组列表选中变化，传入模组文件夹名（内部名）。
  void selectMod(const QString& modName);

private slots:
  void tick();

private:
  QString modsDir() const;
  QString modlistPath() const;
  QStringList enabledMods(const QString& path) const;
  void buildRoster();
  QSet<QString> codesForMod(const QString& modDir);
  void highlight(const QSet<QString>& codes);
  static QString sanitizeKey(const QString& s);
  static QString elideText(const QString& text, int maxChars, const QFont& font);

  MOBase::IOrganizer* m_organizer = nullptr;
  QString m_game;
  QScrollArea* m_scroll = nullptr;
  QGridLayout* m_grid = nullptr;
  QLabel* m_summary = nullptr;
  QMap<QString, QWidget*> m_cells;
  QMap<QString, QLabel*> m_cellLabels;
  QMap<QString, QSet<QString>> m_modCodes;
  QSet<QString> m_allCodes;
  QString m_currentMod;
  QString m_lastStamp;
  QTimer* m_timer = nullptr;
};
