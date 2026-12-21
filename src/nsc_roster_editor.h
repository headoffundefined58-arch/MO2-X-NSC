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
#include <QPoint>
#include <QSet>

#include "nsc_roster.h"
#include "nsc_icon_source.h"

class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QShowEvent;
class QMimeData;
class QMouseEvent;
class QPaintEvent;
class QSpinBox;

namespace nsc {

// 拖拽标识：一条 CSP 记录 + 它所在列表，1:1 对应原版 LBoxSort_OnDrop
// 用 sender_name 判定来源。序列化进 MIME，让目标 widget 知道来源列表。
static const char* kRosterEntryMime = "application/x-nsc-roster-entry";

// 四列，完整对应作者 CharacterRosterEditorView 的四个 ListBox：
//   GameSlots           = CharacterIconListPreview
//   SlotCostumes        = CharacterCostumeIconListPreview
//   Placeholders        = CharacterPlaceHolderIconListPreview
//   PlaceholderCostumes = PlaceholderCostumeIconListPreview
enum class ListKind { GameSlots, SlotCostumes, Placeholders, PlaceholderCostumes };

struct DragItem {
  ListKind from = ListKind::Placeholders;
  QByteArray code;
  int page = -1;
  int slot = -1;
  int costume = 0;
  QByteArray serialize() const;
  static DragItem deserialize(const QByteArray& data);
};

/// 一条扁平选人记录，1:1 对应原版 CharacterSelectParamModel 的核心字段。
/// page=-1 即占位区；costume=0 是角色本体，>0 是时装。
struct RosterEntry {
  QByteArray code;      // CSP_code
  int page = -1;        // PageIndex
  int slot = -1;        // SlotIndex
  int costume = 0;      // CostumeIndex
};

/// 一条 ADD 记录的归属信息（modDir/iniPath/真实头像），按 code 索引。
struct EntryMeta {
  QString modDir;
  QString iniPath;
  QPixmap icon;
};

/// 头像格数据。
struct AvatarTile {
  QString code;
  QPixmap icon;
  DragItem item;
  QString badge;         ///< 右下角短标记（×N / 序号）
};

/// 头像网格基类：头像填满、底部黑条显示代码 + 短标记。
class AvatarGrid : public QWidget
{
  Q_OBJECT
public:
  explicit AvatarGrid(QWidget* parent = nullptr);
  QSize sizeHint() const override;
  void setTiles(const QVector<AvatarTile>& tiles);
  void setSelected(int index);
signals:
  void clicked(int index);
  void itemDropped(DragItem item);
protected:
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
  void paintEvent(QPaintEvent* e) override;
  int tileAt(const QPoint& pos, int& index) const;
  QVector<AvatarTile> m_tiles;
private:
  QPoint m_pressPos;
  int m_pressed = -1;
  int m_selected = -1;
};

/// 占位忍者头像网格：整组 CSP_code（同 slot 本体 + 时装）可拖入。
class PlaceholderGrid : public AvatarGrid
{
  Q_OBJECT
public:
  explicit PlaceholderGrid(QWidget* parent = nullptr);
  void setEntries(const QList<QPair<RosterEntry, QVector<DragItem>>>& groups,
                  const QVector<QPixmap>& icons);
};

/// 时装列表：游戏槽位时装 / 占位忍者时装共用，靠 m_kind 标记拖出来源。
class CostumeList : public QListWidget
{
  Q_OBJECT
public:
  explicit CostumeList(ListKind kind, QWidget* parent = nullptr);
  void setItems(const QVector<DragItem>& items, const QVector<QPixmap>& icons);
signals:
  void itemDropped(DragItem item);
  void itemDroppedOn(DragItem item, DragItem target);  ///< 带目标行，供同列表排序
protected:
  void startDrag();
  void mouseMoveEvent(QMouseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
private:
  ListKind m_kind = ListKind::SlotCostumes;
  QVector<DragItem> m_items;
};

/// 左侧「游戏槽位」网格：当前页 1..24 格，可拖出本体/接收拖入。
class GameSlots : public QWidget
{
  Q_OBJECT
public:
  struct Cell {
    QVector<DragItem> items;  // 本体 + 该槽的 costume
    QVector<QPixmap> icons;   // 与 items 一一对应
    bool isAdd = false;
  };

  explicit GameSlots(QWidget* parent = nullptr);
  void setCells(const QVector<Cell>& cells, int page);
  QSize sizeHint() const override;
signals:
  void slotClicked(int slot);
  void slotCleared(int slot);
  void itemDropped(int slot, DragItem item);
protected:
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
  void paintEvent(QPaintEvent* e) override;
  bool cellAt(const QPoint& pos, int& slot) const;
private:
  int m_page = 0;
  QVector<Cell> m_cells;
  QPoint m_pressPos;
  int m_pressedSlot = -1;
};

/// MO2 工具菜单里的 Character Roster Editor：完整移植 NSC 管理器四列编辑器。
/// 四列：游戏槽位 / 选中槽时装 / ADD 忍者（未分配） / 选中占位忍者时装。
/// 底部页码 +「刷新列表」「还原点」「还原初始表」「保存分配」。
/// 数据层为扁平 fullList；全部 16 分支拖放、服装排序、槽位冲突校验均在。
class NscRosterEditor : public QDialog
{
  Q_OBJECT

public:
  explicit NscRosterEditor(const QString& basePath, const QString& modsPath,
                           const QString& modlistFile, const QString& game,
                           QWidget* parent = nullptr);

protected:
  void showEvent(QShowEvent* e) override;

private slots:
  void refreshList();
  void save();
  void restoreRoster();
  void restoreInitialTable();
  void onPageChanged(int page);
  void onSlotClicked(int slot);
  void onSlotCleared(int slot);
  void onGameSlotDrop(int slot, DragItem item);
  void onSlotCostumeDrop(DragItem item, DragItem target);
  void onPlaceholderClicked(int index);
  void onPlaceholderDrop(DragItem item);
  void onPlaceholderCostumeDrop(DragItem item, DragItem target);

private:
  // --- 原版 ViewModel 派生列表 ---
  QList<int> gameRowIndices(int page) const;
  QList<int> placeholderIndices() const;
  QList<int> slotCostumeIndices(int page, int slot) const;
  QList<int> placeholderCostumeIndices(int slot) const;

  // --- 原版拖放原语 ---
  void replaceSlots(int sourcePage, int sourceSlot, int targetPage, int targetSlot = -1);
  void moveOnlyBaseCostume(int sourcePage, int sourceSlot, int targetPage);
  void convertCostumeToSlot(int page, int slot, int costume, int targetPage);
  void swapCostumeIndices(int page, int slot, int c1, int c2);
  void appendAsCostume(int srcPage, int srcSlot, int srcCostume,
                       int dstPage, int dstSlot);
  int freeSlotOnPage(int page) const;
  int lastSlotOnPage(int page) const;
  int findIndex(int page, int slot, int costume) const;
  void sortFullList();

  void loadFullList();
  void rebuild();
  void rebuildSlots();
  void rebuildSlotCostumes();
  void rebuildPlaceholders();
  void rebuildPlaceholderCostumes();
  QPixmap iconFor(const RosterEntry& e) const;
  QPixmap iconForMod(const RosterEntry& e) const;
  DragItem dragItemFor(int index, ListKind from) const;

  QString m_basePath;
  QString m_modsPath;
  QString m_modlistFile;
  QString m_game;
  QList<RosterEntry> m_fullList;
  QMap<QByteArray, EntryMeta> m_meta;
  QSet<QByteArray> m_vanillaBases;
  IconSource::IconSource* m_iconSource = nullptr;

  GameSlots* m_slots = nullptr;
  CostumeList* m_slotCostumes = nullptr;
  PlaceholderGrid* m_placeholders = nullptr;
  CostumeList* m_placeholderCostumes = nullptr;
  QSpinBox* m_pageSpin = nullptr;

  int m_currentPage = 0;
  int m_selectedSlot = 1;
  int m_selectedPhIndex = -1;
  int m_selectedPhSlot = -1;
};

}  // namespace nsc
