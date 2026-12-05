#pragma once

#include "appcontroller.h"

#include <QPointer>
#include <QQuickItem>

class I420VideoItem : public QQuickItem {
  Q_OBJECT
  Q_PROPERTY(bool demandEnabled READ demandEnabled WRITE setDemandEnabled NOTIFY demandEnabledChanged)
  Q_PROPERTY(AppController* controller READ controller WRITE setController
                 NOTIFY controllerChanged)
  Q_PROPERTY(uint userId READ userId WRITE setUserId NOTIFY userIdChanged)
  Q_PROPERTY(int streamKind READ streamKind WRITE setStreamKind
                 NOTIFY streamKindChanged)

 public:
  explicit I420VideoItem(QQuickItem* parent = nullptr);

  ~I420VideoItem() override;
  bool demandEnabled() const { return demandEnabled_; }
  void setDemandEnabled(bool enabled);
  AppController* controller() const { return controller_; }
  void setController(AppController* controller);
  uint userId() const { return userId_; }
  void setUserId(uint userId);
  int streamKind() const { return streamKind_; }
  void setStreamKind(int streamKind);

 signals:
  void demandEnabledChanged();
  void controllerChanged();
  void userIdChanged();
  void streamKindChanged();

 protected:
  void itemChange(ItemChange change, const ItemChangeData& data) override;
  void geometryChange(const QRectF& now, const QRectF& before) override;
  QSGNode* updatePaintNode(QSGNode* oldNode,
                           UpdatePaintNodeData* data) override;

 private:
  void updateDemand();
  void attachWindow(QQuickWindow* window);
  bool demandEnabled_ = true;
  QPointer<AppController> controller_;
  QMetaObject::Connection frameConnection_, pumpConnection_, windowVisibleConnection_;
  QMetaObject::Connection resetConnection_;
  uint userId_ = 0;
  int streamKind_ = static_cast<int>(zc::StreamKind::Video);
  quint64 sequence_ = 0;
  QRectF paintedBounds_;
  QSize paintedSize_;
  int paintedRotation_=0;
};
