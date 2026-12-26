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

/// 替换 MO2 右侧「内容」页的 NSC 忍者列表（仅 NSC / NS4 实例启用）。
/// 按 NSC 管理器编辑器表单顺序排列原版忍者头像，头像下方是忍者代码；
/// 已启用的 ADD 忍者头像接在末尾（按高亮即可辨认，不额外打文字）。
/// 单选只让左右两边一起亮，不滚动；双击左侧模组或右侧头像才滚动到对应位置。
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
  /// 左侧 MO2 模组双击：滚动到对应忍者头像。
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
  void highlight(const QSet<QString>& codes);
  void scrollToAvatar(const QString& code);
  void selectCodeInModList(const QString& code, bool scroll);
  QStringList ownersForCode(const QString& code) const;
  QSet<QString> codesForMod(const QString& modDir);
  static QString modKind(const QString& modDir);

  MOBase::IOrganizer* m_organizer = nullptr;
  QString m_game;
  QAbstractItemView* m_modView = nullptr;
  QLabel* m_summary = nullptr;
  QScrollArea* m_scroll = nullptr;
  QGridLayout* m_grid = nullptr;
  QMap<QString, QWidget*> m_avatars;
  QStringList m_avatarOrder;
  QMap<QString, QStringList> m_codeMods;
  QSet<QString> m_allCodes;
  QSet<QString> m_activeCodes;
  QString m_currentMod;
  bool m_suppressSelectMod = false;
  QString m_lastStamp;
  QStringList m_enabledNames;
  QTimer* m_timer = nullptr;
};
