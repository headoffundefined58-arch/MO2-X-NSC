#pragma once

#include <QByteArray>
#include <QDialog>
#include <QList>
#include <QListWidget>
#include <QVector>
#include <QSize>
#include <QString>
#include <QMap>
#include <QPixmap>

#include "nsc_roster.h"

class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QLabel;
class QMouseEvent;
class QPaintEvent;
class QPushButton;

namespace nsc {

/// 一个可拖拽的「角色」= 一个注册 ini 里的全部 CSP_code（同一个角色，
/// 多套服装共享一个 page/slot）。玖辛奈 kush00~03 即一组。
struct RosterChar {
  QString iniPath;
  QString modDir;
  QList<QByteArray> codes;  ///< 该角色的 CSP_code 列表（costume 0..n-1）
  int page = -1;
  int slot = -1;
  QString name() const
  {
    return codes.isEmpty() ? QStringLiteral("?") : QString::fromUtf8(codes.first());
  }
  /// 首个 code 对应的头像资源路径（内嵌 qrc），找不到返回空。
  QPixmap icon() const;
};

/// 角色池：拖拽源。item 的 UserRole 存 RosterChar 索引。
class RosterPool : public QListWidget
{
  Q_OBJECT
public:
  explicit RosterPool(QWidget* parent = nullptr);
};

/// 页 × 槽网格：放置目标。page 0..N-1，每页 slot 1..24（6 列 × 4 行）。
/// 拖入角色 → charDropped(charIndex, page, slot)；双击已占格 → charReturned(charIndex)。
class RosterGrid : public QWidget
{
  Q_OBJECT
public:
  explicit RosterGrid(QWidget* parent = nullptr);
  /// occupant[page*25+slot] = charIndex 或 -1；icons[charIndex] = 头像（可空）
  void setData(int pages, const QVector<int>& occupant, const QVector<QPixmap>& icons);
  QSize sizeHint() const override;
signals:
  void charDropped(int charIndex, int page, int slot);
  void charReturned(int charIndex);
protected:
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void paintEvent(QPaintEvent* e) override;
private:
  bool cellAt(const QPoint& pos, int& page, int& slot) const;
  int m_pages = 8;
  QVector<int> m_occupant;
  QVector<QPixmap> m_icons;
};

/// MO2 内置角色名单编辑器（F3 打开）。
/// 左：角色池；右：page × slot 网格，拖拽放置。
/// 保存走 Roster::writeAssignments 写回各 mod 的 character_config.ini。
class NscRosterEditor : public QDialog
{
  Q_OBJECT

public:
  explicit NscRosterEditor(const QString& basePath, const QString& profile,
                           const QString& game, QWidget* parent = nullptr);

private slots:
  void refresh();
  void save();
  void clearAll();
  void restoreRoster();  ///< 还原点：所有启用 ADD 的 ini 写 EnableRosterChange=false
  void onCharDropped(int charIndex, int page, int slot);
  void onCharReturned(int charIndex);

private:
  void rebuild();
  void rebuildPool();
  void loadChars();
  int maxPage() const;

  QString m_basePath;
  QString m_profile;
  QString m_game;
  QList<RosterChar> m_chars;  ///< 索引 = 拖拽 mimeData 携带的 charIndex
  RosterPool* m_pool = nullptr;
  RosterGrid* m_grid = nullptr;
  QLabel* m_status = nullptr;
};

}  // namespace nsc
