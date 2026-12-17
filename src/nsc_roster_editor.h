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
class QMimeData;
class QMouseEvent;
class QPaintEvent;
class QSpinBox;

namespace nsc {

// 拖拽标识：一条 CSP 记录 + 它所在列表，1:1 对应原版 LBoxSort_OnDrop
// 用 sender_name 判定来源。序列化进 MIME，让目标 widget 知道来源列表。
static const char* kRosterEntryMime = "application/x-nsc-roster-entry";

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
/// page=-1 即 placeholder 区；costume=0 是角色本体，>0 是时装。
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
  void itemDropped(DragItem item);  // 占位区作为拖入目标
protected:
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
  void paintEvent(QPaintEvent* e) override;
  virtual DragItem itemAt(int index) const = 0;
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
  /// entries = 每个占位角色的本体记录（costume==0）；codes 由主类按 slot 派生。
  void setEntries(const QList<QPair<RosterEntry, QVector<DragItem>>>& groups,
                  const QVector<QPixmap>& icons);
protected:
  DragItem itemAt(int index) const override;
};

/// 占位时装头像网格：单个 costume 记录可拖。
class PlaceholderCostumeGrid : public AvatarGrid
{
  Q_OBJECT
public:
  explicit PlaceholderCostumeGrid(QWidget* parent = nullptr);
  void setItems(const QVector<DragItem>& items, const QVector<QPixmap>& icons);
protected:
  DragItem itemAt(int index) const override;
};

/// 游戏槽位的时装列表：显示选中 slot 的 costume>0 记录，可拖出/接收。
class CostumeList : public QListWidget
{
  Q_OBJECT
public:
  explicit CostumeList(QWidget* parent = nullptr);
  void setItems(const QVector<DragItem>& items, const QVector<QPixmap>& icons);
signals:
  void itemDropped(DragItem item);
protected:
  void startDrag();
  void mouseMoveEvent(QMouseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dragMoveEvent(QDragMoveEvent* e) override;
  void dropEvent(QDropEvent* e) override;
private:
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
  int bodyAt(int slot) const;  ///< 返回该槽本体的 DragItem 有效性
private:
  int m_page = 0;
  QVector<Cell> m_cells;
  QPoint m_pressPos;
  int m_pressedSlot = -1;
};

/// MO2 工具菜单里的 Character Roster Editor：忠实移植 NSC 管理器。
/// 左侧游戏槽位 / 中部选中槽的时装 / 右侧占位忍者 / 最右占位时装；
/// 底部页码 +「还原点」「保存分配」。数据层为扁平 fullList。
class NscRosterEditor : public QDialog
{
  Q_OBJECT

public:
  explicit NscRosterEditor(const QString& basePath, const QString& modsPath,
                           const QString& modlistFile, const QString& game,
                           QWidget* parent = nullptr);

private slots:
  void save();
  void restoreRoster();
  void restoreInitialTable();  // 还原到模组作者预设的初始归属
  void openMovesetBinder();    // 招式绑时装：ADD 招式包 -> 原版角色时装
  void onPageChanged(int page);
  void onSlotClicked(int slot);
  void onSlotCleared(int slot);
  void onGameSlotDrop(int slot, DragItem item);
  void onSlotCostumeDrop(DragItem item);
  void onPlaceholderClicked(int index);
  void onPlaceholderDrop(DragItem item);
  void onPlaceholderCostumeDrop(DragItem item);

private:
  // --- 原版 ViewModel 派生列表 ---
  QList<int> gameRowIndices(int page) const;          // CharacterList
  QList<int> placeholderIndices() const;              // CharacterPlaceHolderList
  QList<int> slotCostumeIndices(int page, int slot) const;  // CostumePlaceHolderList
  QList<int> placeholderCostumeIndices(int slot) const;     // PlaceholderCostumePlaceHolderList

  // --- 原版拖放原语 ---
  void replaceSlots(int sourcePage, int sourceSlot, int targetPage, int targetSlot = -1);
  void moveOnlyBaseCostume(int sourcePage, int sourceSlot, int targetPage);
  void convertCostumeToSlot(int page, int slot, int costume, int targetPage);
  void swapCostumeIndices(int page, int slot, int c1, int c2);
  int freeSlotOnPage(int page) const;
  int lastSlotOnPage(int page) const;
  int findIndex(int page, int slot, int costume) const;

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
  QString m_modsPath;      ///< MO2 IOrganizer::modsPath()，模组真实目录
  QString m_modlistFile;   ///< MO2 profilePath()/modlist.txt
  QString m_game;
  QList<RosterEntry> m_fullList;        // 原版 CharacterFullList
  QMap<QByteArray, EntryMeta> m_meta;   // code(lower) -> 归属/头像
  QSet<QByteArray> m_vanillaBases;      // 原版角色 base，用于区分 ADD 时装
  IconSource::IconSource* m_iconSource = nullptr;  ///< 模组真实头像提取器

  GameSlots* m_slots = nullptr;
  CostumeList* m_slotCostumes = nullptr;
  PlaceholderGrid* m_placeholders = nullptr;
  PlaceholderCostumeGrid* m_placeholderCostumes = nullptr;
  QSpinBox* m_pageSpin = nullptr;

  int m_currentPage = 0;
  int m_selectedSlot = 1;       // SelectedCharacterIndex + 1
  int m_selectedPhSlot = -1;    // SelectedPlaceholderCharacterIndex 对应的 slot
  int m_selectedPhIndex = -1;   // 占位列表中的索引
};

}  // namespace nsc
