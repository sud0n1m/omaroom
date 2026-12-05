#include "productenv.h"
#include "yuvvideoitem.h"
#include "videofit.h"
#include "zc/video_resolution.h"

#include <QImage>
#include <QMatrix4x4>
#include <QQuickWindow>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGTexture>
#ifdef OMAROOM_RHI_PLANES
#include <rhi/qrhi.h>
#endif

#include <cmath>
#include <limits>
#include <cstring>
#include <memory>

namespace {

#ifdef OMAROOM_RHI_PLANES
// QRhi is Qt's portable rendering interface (GuiPrivate, matching Qt version).
// Keep native textures alive across frames. QByteArray sharing retains the
// FrameHub slot until QRhi has copied/staged the upload; no RGBX expansion.
class PlaneTexture final : public QSGTexture {
 public:
  explicit PlaneTexture(QSize size) : size_(size) {
    setFiltering(Linear);
    setHorizontalWrapMode(ClampToEdge);
    setVerticalWrapMode(ClampToEdge);
  }
  qint64 comparisonKey() const override { return reinterpret_cast<qint64>(this); }
  QRhiTexture* rhiTexture() const override { return texture_.get(); }
  QSize textureSize() const override { return size_; }
  bool hasAlphaChannel() const override { return false; }
  bool hasMipmaps() const override { return false; }
  void setPlane(const QByteArray& bytes) { pending_ = bytes; }
  void commitTextureOperations(QRhi* rhi, QRhiResourceUpdateBatch* batch) override {
    if (pending_.isEmpty()) return;
    if (!texture_) {
      texture_.reset(rhi->newTexture(QRhiTexture::R8, size_));
      if (!texture_->create()) { texture_.reset(); qWarning("Cannot create I420 R8 plane"); return; }
    }
    QRhiTextureSubresourceUploadDescription upload(pending_);
    upload.setDataStride(static_cast<quint32>(size_.width()));
    batch->uploadTexture(texture_.get(), QRhiTextureUploadDescription({{0, 0, upload}}));
    pending_.clear();
  }
 private:
  QSize size_;
  QByteArray pending_;
  std::unique_ptr<QRhiTexture> texture_;
};

#endif

class I420Material;

class I420Shader final : public QSGMaterialShader {
 public:
  I420Shader() {
    setShaderFileName(VertexStage, QStringLiteral(":/shaders/i420.vert.qsb"));
    setShaderFileName(FragmentStage, QStringLiteral(":/shaders/i420.frag.qsb"));
  }

  bool updateUniformData(RenderState& state, QSGMaterial*, QSGMaterial*) override {
    QByteArray* uniforms = state.uniformData();
    bool changed = false;
    if (state.isMatrixDirty()) {
      const QMatrix4x4 matrix = state.combinedMatrix();
      std::memcpy(uniforms->data(), matrix.constData(), 64U);
      changed = true;
    }
    if (state.isOpacityDirty()) {
      const float opacity = state.opacity();
      std::memcpy(uniforms->data() + 64, &opacity, sizeof(opacity));
      changed = true;
    }
    return changed;
  }

  void updateSampledImage(RenderState&, int binding, QSGTexture** texture,
                          QSGMaterial* newMaterial, QSGMaterial*) override;
};

class I420Material final : public QSGMaterial {
 public:
  ~I420Material() override {
    delete y;
    delete u;
    delete v;
  }

  QSGMaterialType* type() const override {
    static QSGMaterialType materialType;
    return &materialType;
  }

  QSGMaterialShader* createShader(QSGRendererInterface::RenderMode) const override {
    return new I420Shader;
  }

  int compare(const QSGMaterial* other) const override {
    const auto* material = static_cast<const I420Material*>(other);
    if (y == material->y && u == material->u && v == material->v) {
      return 0;
    }
    return y < material->y ? -1 : 1;
  }

#ifdef OMAROOM_RHI_PLANES
  void updatePlanes(const VideoFrame& frame) {
    const QSize chroma(frame.size.width() / 2, frame.size.height() / 2);
    if (!y || y->textureSize() != frame.size) {
      replaceTextures(new PlaneTexture(frame.size), new PlaneTexture(chroma), new PlaneTexture(chroma));
    }
    static_cast<PlaneTexture*>(y)->setPlane(frame.y);
    static_cast<PlaneTexture*>(u)->setPlane(frame.u);
    static_cast<PlaneTexture*>(v)->setPlane(frame.v);
  }

#endif

  void replaceTextures(QSGTexture* newY, QSGTexture* newU, QSGTexture* newV) {
    delete y;
    delete u;
    delete v;
    y = newY;
    u = newU;
    v = newV;
    for (QSGTexture* texture : {y, u, v}) {
      texture->setFiltering(QSGTexture::Linear);
      texture->setHorizontalWrapMode(QSGTexture::ClampToEdge);
      texture->setVerticalWrapMode(QSGTexture::ClampToEdge);
    }
  }

  QSGTexture* y = nullptr;
  QSGTexture* u = nullptr;
  QSGTexture* v = nullptr;
};

void I420Shader::updateSampledImage(RenderState& state, int binding,
                                    QSGTexture** texture,
                                    QSGMaterial* newMaterial, QSGMaterial*) {
  auto* material = static_cast<I420Material*>(newMaterial);
  if (binding == 1) {
    *texture = material->y;
  } else if (binding == 2) {
    *texture = material->u;
  } else if (binding == 3) {
    *texture = material->v;
  }
  if (*texture) {
    (*texture)->commitTextureOperations(state.rhi(),
                                        state.resourceUpdateBatch());
  }
}

QImage planeImage(const QByteArray& bytes, int width, int height) {
  QImage image(width, height, QImage::Format_RGBX8888);
  const auto* source = reinterpret_cast<const uchar*>(bytes.constData());
  for (int row = 0; row < height; ++row) {
    uchar* destination = image.scanLine(row);
    for (int column = 0; column < width; ++column) {
      const uchar value = source[row * width + column];
      destination[column * 4] = value;
      destination[column * 4 + 1] = value;
      destination[column * 4 + 2] = value;
      destination[column * 4 + 3] = 255;
    }
  }
  return image;
}

}  // namespace

I420VideoItem::I420VideoItem(QQuickItem* parent) : QQuickItem(parent) {
  setFlag(ItemHasContents, true);
  connect(this, &QQuickItem::visibleChanged, this, [this] {
    if (controller_ && omaroom::environmentIsSet("OMAROOM_GUI_TRACE")) controller_->logTelemetry("video-item",QString("visible=%1 item=%2 user=%3").arg(isVisible()).arg(quintptr(this),0,16).arg(userId_));
    updateDemand();
  });
  connect(this, &QQuickItem::windowChanged, this, &I420VideoItem::attachWindow);
  attachWindow(window());
}

void I420VideoItem::attachWindow(QQuickWindow* w) {
  disconnect(pumpConnection_);
  disconnect(windowVisibleConnection_);
  if (w) {
    windowVisibleConnection_=connect(w, &QWindow::visibleChanged, this, &I420VideoItem::updateDemand);
    // The controller pumps pending (not yet due) frames after each swap and
    // wakes this item through its frame demand on the next presentation tick.
    if (controller_) controller_->watchVideoWindow(w);
  }
  updateDemand();
}

I420VideoItem::~I420VideoItem() {
  // QQuickItem destruction can emit windowChanged after this derived type is
  // gone. Do not dispatch its self-connections to derived member functions.
  disconnect(this,nullptr,this,nullptr);
  if (controller_ && omaroom::environmentIsSet("OMAROOM_GUI_TRACE")) controller_->logTelemetry("video-item",QString("destroy item=%1 user=%2").arg(quintptr(this),0,16).arg(userId_));
  if (controller_) { controller_->removeVideoDemand(this); controller_->removeFrameDemand(this); }
}
void I420VideoItem::setDemandEnabled(bool enabled) {
  if (demandEnabled_ == enabled) return;
  demandEnabled_ = enabled;
  emit demandEnabledChanged();
  updateDemand();
}
void I420VideoItem::itemChange(ItemChange change, const ItemChangeData& data) {
  QQuickItem::itemChange(change, data);
  if (change == ItemDevicePixelRatioHasChanged) updateDemand();
}
void I420VideoItem::geometryChange(const QRectF& now, const QRectF& before) {
  QQuickItem::geometryChange(now, before);
  updateDemand();
}
void I420VideoItem::updateDemand() {
  if (!controller_) return;
  // Top-level visibility is owned by WindowActivity (with debounce). Removing
  // demand here would destroy renderers before its suspension can retain them.
  const bool visible = demandEnabled_ && isVisible() && window();
  if (!visible) {
    controller_->removeVideoDemand(this);
    controller_->removeFrameDemand(this);
    return;
  }
  const qreal scale = window()->devicePixelRatio();
  const auto w=width()*scale, h=height()*scale;
  // Layouts can briefly publish infinite geometry while delegates are created.
  // Never round it to int or request a nonsensical SDK video resolution.
  if (!std::isfinite(w) || !std::isfinite(h) || w<=0 || h<=0 ||
      w>=std::numeric_limits<int>::max()-1.0 || h>=std::numeric_limits<int>::max()-1.0) {
    controller_->removeVideoDemand(this);
    controller_->removeFrameDemand(this);
    return;
  }
  const QSize pixels(qRound(w),qRound(h));
  controller_->setFrameDemand(this,userId_,streamKind_,pixels);
  if (streamKind_==static_cast<int>(zc::StreamKind::Share)) {
    controller_->removeVideoDemand(this);
    return;
  }
  controller_->setVideoDemand(this, userId_, pixels,
      userId_ == 0 && width() > window()->width() * 0.6 && height() > window()->height() * 0.5);
}

void I420VideoItem::setController(AppController* controller) {
  if (controller_ == controller) {
    return;
  }
  if (frameConnection_) {
    disconnect(frameConnection_);
  }
  disconnect(resetConnection_);
  if (controller_) { controller_->removeVideoDemand(this); controller_->removeFrameDemand(this); }
  controller_ = controller;
  if (controller_ && omaroom::environmentIsSet("OMAROOM_GUI_TRACE")) controller_->logTelemetry("video-item",QString("attach item=%1").arg(quintptr(this),0,16));
  sequence_ = 0;
  if (controller_) {
    resetConnection_ = connect(controller_, &AppController::framesReset, this, [this] { update(); });
    // New frames wake this item directly through its frame demand
    // (AppController::dispatchFrame), not via a broadcast to every tile.
    if (window()) controller_->watchVideoWindow(window());
  }
  updateDemand();
  emit controllerChanged();
  update();
}

void I420VideoItem::setUserId(uint userId) {
  if (userId_ == userId) {
    return;
  }
  userId_ = userId;
  sequence_ = 0;
  updateDemand();
  emit userIdChanged();
  update();
}

void I420VideoItem::setStreamKind(int streamKind) {
  if (streamKind_ == streamKind) {
    return;
  }
  streamKind_ = streamKind;
  sequence_ = 0;
  updateDemand();
  emit streamKindChanged();
  update();
}

QSGNode* I420VideoItem::updatePaintNode(QSGNode* oldNode,
                                        UpdatePaintNodeData*) {
  // The node owns the uploaded textures. Retaining a CPU frame in a hidden
  // gallery/speaker/filmstrip item can pin every slot of FrameHub's fixed pool.
  // PlaneTexture keeps bytes only until QRhi stages the upload.
  VideoFrame frame;
  const auto uploadStart=std::chrono::steady_clock::now();
  auto* node = static_cast<QSGGeometryNode*>(oldNode);
  bool missing=true;
  const bool hasFrame =
      controller_ &&
      controller_->takeFrame(userId_, static_cast<zc::StreamKind>(streamKind_),
                             0, &frame, &missing);
  if (!hasFrame && !missing) {
    // Pending due time or producer contention is not end-of-stream. The
    // frameSwapped pump requests the next vsync while work remains queued.
    return node;
  }
  if (!hasFrame) {
    sequence_ = 0;
    if (node && controller_ && omaroom::environmentIsSet("OMAROOM_GUI_TRACE")) controller_->logTelemetry("video-item",QString("missing-frame item=%1").arg(quintptr(this),0,16));
    delete node;
    return nullptr;
  }

  const bool newNode=!node;
  const bool hasNewFrame = newNode || frame.sequence != sequence_;
  if (!node) {
    node = new QSGGeometryNode;
    auto* geometry = new QSGGeometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4);
    geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);
    node->setGeometry(geometry);
    node->setFlag(QSGNode::OwnsGeometry);
    node->setMaterial(new I420Material);
    node->setFlag(QSGNode::OwnsMaterial);
  }

  if (!zc::receive_optimization() || newNode || paintedBounds_!=boundingRect() || paintedSize_!=frame.size || paintedRotation_!=frame.rotation) {
    const auto fit = omaroom::fitVideo(boundingRect(), frame.size, frame.rotation);
    QSGGeometry::updateTexturedRectGeometry(node->geometry(), fit.rect,
                                            QRectF(0.0, 0.0, 1.0, 1.0));
    auto* vertices = node->geometry()->vertexDataAsTexturedPoint2D();
    for (size_t i = 0; i < fit.uv.size(); ++i) {
      vertices[i].tx = static_cast<float>(fit.uv[i].x());
      vertices[i].ty = static_cast<float>(fit.uv[i].y());
    }
    node->markDirty(QSGNode::DirtyGeometry);
    paintedBounds_=boundingRect(); paintedSize_=frame.size; paintedRotation_=frame.rotation;
  }

  if (hasNewFrame && window()) {
    const int width = frame.size.width();
    const int height = frame.size.height();
    auto* material = static_cast<I420Material*>(node->material());
#ifdef OMAROOM_RHI_PLANES
    // Explicit legacy switch for A/B diagnostics and non-R8 backends.
    auto* rhi = window()->rhi();
    if (!omaroom::environmentIsSet("OMAROOM_PERF_RGBX") && rhi &&
        rhi->isTextureFormatSupported(QRhiTexture::R8)) {
      if (newNode) controller_->logTelemetry("video-upload",QString("user=%1 path=r8 item=%2 kind=%3").arg(userId_).arg(quintptr(this),0,16).arg(streamKind_));
      material->updatePlanes(frame);
    } else
#endif
    {
      if (newNode) controller_->logTelemetry("video-upload",QString("user=%1 path=rgbx").arg(userId_));
      material->replaceTextures(
          window()->createTextureFromImage(planeImage(frame.y, width, height)),
          window()->createTextureFromImage(planeImage(frame.u, width / 2, height / 2)),
          window()->createTextureFromImage(planeImage(frame.v, width / 2, height / 2)));
    }
    controller_->frameUploaded(userId_,static_cast<zc::StreamKind>(streamKind_),frame.sequence,
      std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-uploadStart).count());
    sequence_ = frame.sequence;
    node->markDirty(QSGNode::DirtyMaterial);
  }
  return node;
}
