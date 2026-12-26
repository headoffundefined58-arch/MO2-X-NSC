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
class QSplitter;
class QTimer;
class QVBoxLayout;

namespace MOBase {
class IOrganizer;
}

/// 替换 MO2 右侧「内容」页的 NSC 忍者/时装面板（仅 NSC / NS4 实例启用）。
/// 左半：按 NSC 管理器编辑器表单顺序排列的忍者头像，头像下方是忍者代码；
/// 右半：选中忍者的全部时装（原版时装 + 已启用模组的 ADD / 替换时装）。
/// 左侧 MO2 模组选中 → 忍者头像滚动定位并高亮，右侧显示其时装；
/// 点击头像或时装 → 左侧 MO2 模组列表滚动定位到对应模组。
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
  void buildCostumes();
  QSet<QString> codesForMod(const QString& modDir);
  void highlight(const QSet<QString>& codes);
  void scrollToAvatar(const QString& code);
  void selectCodeInModList(const QString& code);
  QStringList ownersForCode(const QString& code) const;
  static QString sanitizeKey(const QString& s);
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
  QMap<QString, QStringList> m_codeMods;
  QSet<QString> m_allCodes;
  QSet<QString> m_activeCodes;
  QString m_selectedCode;
  QString m_currentMod;
  QString m_lastStamp;
  QStringList m_enabledNames;
  QTimer* m_timer = nullptr;
};
