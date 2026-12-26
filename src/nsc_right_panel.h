#pragma once

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

class QAbstractItemView;
class QGridLayout;
class QLabel;
class QLayout;
class QScrollArea;
class QVBoxLayout;

namespace MOBase {
class IOrganizer;
}

/// 替换 MO2 右侧「内容」页的 NSC 忍者/时装面板（仅 NSC / NS4 实例启用）。
/// 左半：NSC 管理器编辑器表单顺序的原版忍者头像（头像下方是忍者代码），
///       下方单独提示已启用的 ADD 忍者头像；
/// 右半：选中忍者对应的全部时装（原版时装 + 启用模组的替换/新增时装）。
/// 单选/多选不滚动；双击才滚动到对应位置（左右双向）。
class NscRightPanel : public QWidget
{
  Q_OBJECT

public:
  explicit NscRightPanel(MOBase::IOrganizer* organizer, const QString& game,
                         QAbstractItemView* modView = nullptr,
                         QWidget* parent = nullptr);

public slots:
  void refresh();
  /// 左侧 MO2 模组单选/多选：只高亮，不滚动。
  void selectMod(const QString& modName);
  /// 左侧 MO2 模组双击：滚动到对应忍者头像与时装。
  void scrollToMod(const QString& modName);

private slots:
  void tick();

protected:
  bool eventFilter(QObject* obj, QEvent* event) override;

private:
  QString modsDir() const;
  QString modlistPath() const;
  QStringList enabledMods(const QString& path) const;
  void buildRoster();
  void buildCostumes();
  QWidget* costumeRow(const QString& code, const QString& title,
                      int page, int slot, const QSet<QString>& iconCodes);
  void highlight(const QSet<QString>& codes);
  void scrollToWidget(QScrollArea* area, QWidget* w, QLayout* layout);
  void scrollToCodes(const QSet<QString>& codes);
  void selectCodeInModList(const QString& code, bool scroll);
  QStringList ownersForCode(const QString& code) const;
  QSet<QString> codesForMod(const QString& modDir);
  static QString modKind(const QString& modDir);
  static QString elideText(const QString& text, int maxChars, const QFont& font);

  MOBase::IOrganizer* m_organizer = nullptr;
  QString m_game;
  QAbstractItemView* m_modView = nullptr;
  QLabel* m_summary = nullptr;
  QScrollArea* m_avatarScroll = nullptr;
  QGridLayout* m_avatarGrid = nullptr;
  QScrollArea* m_costumeScroll = nullptr;
  QVBoxLayout* m_costumeBox = nullptr;
  QMap<QString, QWidget*> m_avatars;
  QStringList m_avatarOrder;
  QMap<QString, QWidget*> m_costumes;
  QStringList m_costumeOrder;
  QMap<QString, QString> m_costumeCodes;
  QMap<QString, QStringList> m_codeMods;
  QSet<QString> m_allCodes;
  QSet<QString> m_activeCodes;
  QString m_selectedCode;
  QString m_currentMod;
  bool m_suppressSelectMod = false;
  QString m_lastStamp;
  QStringList m_enabledNames;
  QTimer* m_timer = nullptr;
};
