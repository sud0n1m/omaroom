#pragma once
#include <QAbstractListModel>
#include <QVariantMap>

// Preserve delegate/scenegraph identity across SDK participant snapshots. A
// QVariantList model resets every delegate even for a single talking bit.
class ParticipantModel final : public QAbstractListModel {
 public:
  using QAbstractListModel::QAbstractListModel;
  int rowCount(const QModelIndex& parent = {}) const override {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
  }
  QVariant data(const QModelIndex& index, int role) const override {
    return index.isValid() && index.row()>=0 && index.row()<rows_.size() && role==Qt::UserRole
      ? rows_[index.row()] : QVariant{};
  }
  QHash<int,QByteArray> roleNames() const override { return {{Qt::UserRole,"modelData"}}; }
  void update(const QVariantList& next) {
    for (int row=0; row<next.size(); ++row) {
      const auto id=next[row].toMap().value("id");
      int found=row;
      while (found<rows_.size() && rows_[found].toMap().value("id")!=id) ++found;
      if (found==rows_.size()) {
        beginInsertRows({},row,row); rows_.insert(row,next[row]); endInsertRows();
      } else {
        if (found!=row) {
          beginMoveRows({},found,found,{},row); rows_.move(found,row); endMoveRows();
        }
        if (rows_[row]!=next[row]) {
          rows_[row]=next[row]; emit dataChanged(index(row),index(row),{Qt::UserRole});
        }
      }
    }
    if (rows_.size()>next.size()) {
      beginRemoveRows({},static_cast<int>(next.size()),static_cast<int>(rows_.size())-1);
      rows_.erase(rows_.begin()+next.size(),rows_.end()); endRemoveRows();
    }
  }
 private:
  QVariantList rows_;
};
