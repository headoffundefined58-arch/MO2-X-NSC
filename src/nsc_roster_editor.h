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
#include <QSet>

#include "nsc_roster.h"

class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QMouseEvent;
class QPaintEvent;
class QSpinBox;

namespace nsc {

/// MIME：占位忍者索引（角色整体：一组 CSP_code 共占一格）
static const char* kRosterCharMime = "application/x-nsc-roster-char";
/// MIME：占位时装索引（该角色的第 n 套服装，单独塞进时装列表）
static const char* kRosterCostumeMime = "application/x-nsc-roster-costume";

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
};

/// 占位忍者列表：拖拽源。item 的 UserRole 存 RosterChar 索引。
/// 重写 mimeData 让 QListWidget 默认拖拽携带自定义格式（GameSlots 只认它）。
class PlaceholderList : public QListWidget
{
  Q_OBJECT
public:
  explicit PlaceholderList(QWidget* parent = nullptr);
protected:
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override;
};

/// 占位时装列表：拖拽源。item 的 UserRole = charIndex，UserRole+1 = costumeIndex。
class PlaceholderCostumeList : public QListWidget
{
  Q_OBJECT
public:
  explicit PlaceholderCostumeList(QWidget* parent = nullptr);
protected:
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override;
};

/// 时装列表：可接收占位忍者/占位时装的拖入。
/// drop 时把拖来的 code 追加为当前选中格的下一套服装（max costume +1），
/// 与 NSC 管理器 LBoxSort_OnDrop 的 CharacterCostumeIconListPreview 分支一致。
class CostumeList : public QListWidget
{
  Q_OBJECT
public:
  explicit CostumeList(QWidget* parent = nullptr);
signals:
  void charDropped(int charIndex);
  void costumeDropped(int charIndex, int costumeIndex);
protected:
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
};

/// 左侧「游戏槽位」网格：按原版顺序显示当前页 1..24 格。
/// 每格头像填满（仿官方 64×64 Stretch=Fill），底部只显示角色码 + 格号。
/// 点击选中，双击清空该格的 ADD 分配。
class GameSlots : public QWidget
{
  Q_OBJECT
public:
  struct Cell {
    QVector<QByteArray> codes;
    QVector<QPixmap> icons;
    bool isAdd = false;
  };

  explicit GameSlots(QWidget* parent = nullptr);
  void setCells(const QVector<Cell>& cells, int page);
  QSize sizeHint() const override;
signals:
  void slotClicked(int slot);
  void slotCleared(int slot);
  void charDropped(int charIndex, int slot);
protected:
  void mousePressEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
  void paintEvent(QPaintEvent* e) override;
private:
  bool cellAt(const QPoint& pos, int& slot) const;
  int m_page = 0;
  QVector<Cell> m_cells;  ///< 索引 = slot（0 空置）
};

/// MO2 工具菜单角色名单编辑器：布局仿 NSC 管理器。
/// 左侧原版游戏槽位，中部该槽位的时装列表，右侧可拖入的 ADD 占位忍者
/// 与其时装；底部页码 +「还原点」「保存分配」。
class NscRosterEditor : public QDialog
{
  Q_OBJECT

public:
  explicit NscRosterEditor(const QString& basePath, const QString& profile,
                           const QString& game, QWidget* parent = nullptr);

private slots:
  void save();
  void restoreRoster();
  void onPageChanged(int page);
  void onSlotClicked(int slot);
  void onSlotCleared(int slot);
  void onPlaceholderClicked(QListWidgetItem* item);
  void onCharDropped(int charIndex, int slot);
  void onCostumeDropped(int charIndex, int costumeIndex);
  void onCharCostumeDropped(int charIndex);

private:
  void loadChars();
  void rebuild();
  void rebuildSlots();
  void rebuildPlaceholders();
  void showSlotCostumes(int slot);
  void showPlaceholderCostumes(int charIndex);
  int maxPage() const;
  int firstFreeSlotOnPage(int page) const;
  QPixmap iconFor(const QByteArray& code) const;
  QPixmap iconForMod(const QString& modDir) const;

  QString m_basePath;
  QString m_profile;
  QString m_game;
  QSet<QPair<int, int>> m_vanilla;
  QList<Roster::VanillaRow> m_vanillaRows;
  QList<RosterChar> m_chars;
  QMap<int, int> m_slotOwner;  ///< page*25+slot -> RosterChar 索引

  GameSlots* m_slots = nullptr;
  QVector<GameSlots::Cell> m_currentCells;  ///< 当前页 1..24 格的显示数据
  CostumeList* m_slotCostumes = nullptr;
  PlaceholderList* m_placeholders = nullptr;
  PlaceholderCostumeList* m_placeholderCostumes = nullptr;
  QSpinBox* m_pageSpin = nullptr;
  int m_currentPage = 0;
  int m_selectedSlot = 1;
  int m_selectedPlaceholder = -1;
};

}  // namespace nsc
