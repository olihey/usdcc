#include "usdcc/usd/render_view_panel.h"
#include "usdcc/ui/theme.h"

#include "usdcc/core/log.h"
#include "usdcc/core/worker.h"
#include "usdcc/ui/app_settings.h"
#include "usdcc/ui/panel_icon_button.h"
#include "usdcc/ui/settings_dialog.h"
#include "usdcc/usd/color_management.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/linear_exr.h"
#include "usdcc/usd/render/render_settings_form.h"
#include "usdcc/usd/render/render_spec.h"
#include "usdcc/usd/undo_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/base/gf/camera.h>
#include <pxr/base/gf/frustum.h>
#include <pxr/base/gf/math.h>
#include <pxr/base/gf/range1f.h>
#include <pxr/base/gf/range2d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/base/work/loops.h>

#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QCoreApplication>
#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace usdcc::usd {

namespace {
// The Resolution choices: a scale of the panel's size, or a fixed size.
struct RenderResolution {
    const char* label{};
    double scale{};  // 0 for a fixed size
    QSize size;
};
const RenderResolution kResolutions[] = {
    {"Fit Panel", 1.0, {}},
    {"Fit Panel ½", 0.5, {}},
    {"Fit Panel ¼", 0.25, {}},
    {"1280 × 720", 0.0, {1280, 720}},
    {"1920 × 1080", 0.0, {1920, 1080}},
};

// The Camera menu's entry for the viewport's camera (a prim's is its path).
const QString kViewportCamera = QStringLiteral("viewport");

void appendPaths(std::vector<PXR_NS::SdfPath>& to, const std::vector<PXR_NS::SdfPath>& paths) {
    to.insert(to.end(), paths.begin(), paths.end());
}

// A setting's value in a session (§9): JSON's own kinds, a color as three numbers.
QJsonValue settingJson(const PXR_NS::VtValue& value) {
    if (value.IsHolding<bool>()) return value.UncheckedGet<bool>();
    if (value.IsHolding<int>()) return value.UncheckedGet<int>();
    if (value.IsHolding<unsigned int>()) return static_cast<double>(value.UncheckedGet<unsigned int>());
    if (value.IsHolding<float>()) return static_cast<double>(value.UncheckedGet<float>());
    if (value.IsHolding<double>()) return value.UncheckedGet<double>();
    if (value.IsHolding<std::string>()) return QString::fromStdString(value.UncheckedGet<std::string>());
    if (value.IsHolding<PXR_NS::TfToken>()) return QString::fromStdString(value.UncheckedGet<PXR_NS::TfToken>().GetString());
    if (value.IsHolding<PXR_NS::GfVec3f>()) {
        const PXR_NS::GfVec3f& color = value.UncheckedGet<PXR_NS::GfVec3f>();
        return QJsonArray{color[0], color[1], color[2]};
    }
    if (value.IsHolding<PXR_NS::GfVec3d>()) {  // as a session gave it, for a field not listed now
        const PXR_NS::GfVec3d& color = value.UncheckedGet<PXR_NS::GfVec3d>();
        return QJsonArray{color[0], color[1], color[2]};
    }
    return QJsonValue();
}

// And back, to what setSetting() converts to the field's type.
PXR_NS::VtValue settingValue(const QJsonValue& json) {
    if (json.isBool()) return PXR_NS::VtValue(json.toBool());
    if (json.isDouble()) {
        const double number = json.toDouble();
        // A whole number is an int, which an int field takes and a float field converts.
        if (std::floor(number) == number && std::abs(number) < 2e9) return PXR_NS::VtValue(static_cast<int>(number));
        return PXR_NS::VtValue(number);
    }
    if (json.isString()) return PXR_NS::VtValue(json.toString().toStdString());
    if (json.isArray() && json.toArray().size() == 3) {
        const QJsonArray rgb = json.toArray();
        return PXR_NS::VtValue(PXR_NS::GfVec3d(rgb[0].toDouble(), rgb[1].toDouble(), rgb[2].toDouble()));
    }
    return {};
}
}  // namespace

// --- Cameras -------------------------------------------------------------------------

RenderCamera viewportRenderCamera(const ViewportViewPanel& viewport) {
    const PXR_NS::GfFrustum frustum = viewport.hydraWindow()->frustum();
    RenderCamera camera;
    camera.cameraToWorld = frustum.ComputeViewInverse();
    const PXR_NS::GfRange2d window = frustum.GetWindow();
    camera.aspect = window.GetSize()[1] > 0.0 ? window.GetSize()[0] / window.GetSize()[1] : 1.0;
    // Its own field of view: a stage camera's lens, or one the orbit camera took from it
    // (docs/done/VIEWPORT_CAMERA.md §2.3). The window is one unit in front of the eye.
    const HydraViewportWindow* hydra = viewport.hydraWindow();
    camera.fovY = hydra->isLookingThroughStageCamera() && frustum.GetProjectionType() == PXR_NS::GfFrustum::Perspective
                      ? PXR_NS::GfRadiansToDegrees(2.0 * std::atan(window.GetSize()[1] / 2.0))
                      : hydra->fieldOfView();
    camera.fovX = scaledFov(camera.fovY, camera.aspect);
    camera.nearClip = frustum.GetNearFar().GetMin();
    camera.farClip = frustum.GetNearFar().GetMax();
    if (frustum.GetProjectionType() == PXR_NS::GfFrustum::Orthographic) {
        camera.orthographic = true;
        camera.orthoWidth = window.GetSize()[0];
    }
    return camera;
}

std::vector<PXR_NS::SdfPath> cameraPrims(const StageRefPtr& stage) {
    std::vector<PXR_NS::SdfPath> paths;
    if (!stage) return paths;
    for (const PXR_NS::UsdPrim& prim : stage->usdStage()->Traverse()) {
        if (prim.IsA<PXR_NS::UsdGeomCamera>()) paths.push_back(prim.GetPath());
    }
    return paths;
}

// --- The image -----------------------------------------------------------------------

RenderImageView::RenderImageView(QWidget* parent) : QWidget(parent) {
    setMinimumSize(64, 64);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void RenderImageView::setImage(QImage image) {
    m_image = std::move(image);
    update();
}

void RenderImageView::setMessage(const QString& message) {
    m_message = message;
    if (m_presentation) m_presentation->setVisible(message.isEmpty());
    update();
}

void RenderImageView::setPresentationWidget(QWidget* widget) {
    if (m_presentation == widget) return;
    delete m_presentation;
    m_presentation = widget;
    if (!layout()) {
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(0, 0, 0, 0);
    }
    if (widget) {
        layout()->addWidget(widget);
        widget->setVisible(m_message.isEmpty());
    }
}

void RenderImageView::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(24, 24, 26));
    if (!m_image.isNull()) {
        QRect target(QPoint(0, 0), m_image.size().scaled(size(), Qt::KeepAspectRatio));
        target.moveCenter(rect().center());
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(target, m_image);
    }
    if (!m_message.isEmpty()) {
        painter.setPen(QColor(205, 205, 210));
        painter.drawText(rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap, m_message);
    }
}

void RenderImageView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    Q_EMIT resized();
}

// --- The panel -----------------------------------------------------------------------

RenderViewPanel::RenderViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title, QWidget* parent)
    : usdcc::ui::ViewPanel(stageManager, std::move(stage), title, parent) {
    // Not collapsible to a window edge: its picture is, or may be, a native window.
    setFeature(ads::CDockWidget::DockWidgetPinnable, false);
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* row = new QHBoxLayout(toolbar);
    addPanelControls(row);

    // The toolbar holds icons only; the other controls are in the options menu.
    const auto iconButton = [toolbar](const char* name, const char* icon, const QString& text, const QString& tip) {
        auto* button = new usdcc::ui::PanelIconButton(QStringLiteral(":/usdcc/theme/%1.png").arg(QLatin1String(icon)), tip, toolbar);
        button->setObjectName(QLatin1String(name));
        button->setText(text);  // not shown; for accessibility and tests
        return button;
    };
    m_renderButton = iconButton("renderButton", "play", tr("Render"), tr("Render"));
    m_renderButton->setCheckable(true);
    connect(m_renderButton, &QToolButton::toggled, this, &RenderViewPanel::onRenderToggled);
    m_refreshButton = iconButton("renderRefresh", "reload", tr("Refresh"), tr("Refresh: send the stage to the renderer again"));
    connect(m_refreshButton, &QToolButton::clicked, this, &RenderViewPanel::onRefresh);

    // These hold the choices the options menu shows (populateOptionsMenu()), and aren't
    // shown themselves.
    m_cameraCombo = new QComboBox(container);
    m_cameraCombo->hide();
    m_cameraCombo->setObjectName(QStringLiteral("renderCamera"));
    m_cameraCombo->setToolTip(tr("What the image is seen through"));
    m_cameraCombo->addItem(tr("Viewport Camera"), kViewportCamera);
    connect(m_cameraCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() { sendCamera(); });

    m_resolutionCombo = new QComboBox(container);
    m_resolutionCombo->hide();
    m_resolutionCombo->setObjectName(QStringLiteral("renderResolution"));
    m_resolutionCombo->setToolTip(tr("The image's size"));
    for (const RenderResolution& resolution : kResolutions) {
        m_resolutionCombo->addItem(QString::fromUtf8(resolution.label));
    }
    connect(m_resolutionCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() { sendSize(); });

    m_extraToolbar = new QHBoxLayout();
    m_extraToolbar->setContentsMargins(0, 0, 0, 0);

    m_liveCheck = new QCheckBox(tr("Update on Edits"), container);
    m_liveCheck->hide();
    m_liveCheck->setObjectName(QStringLiteral("renderLive"));
    m_liveCheck->setChecked(true);
    m_liveCheck->setToolTip(tr("Render again after the stage is edited"));
    connect(m_liveCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) {
            m_editTimer->stop();
            m_pendingChanges = {};
        }
    });

    // A pinned options menu shows them as widgets: it follows their changes.
    connect(m_cameraCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() { notifyOptionsChanged(); });
    connect(m_resolutionCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() { notifyOptionsChanged(); });
    connect(m_liveCheck, &QCheckBox::toggled, this, [this]() { notifyOptionsChanged(); });

    m_saveButton = iconButton("renderSave", "save", tr("Save Image…"), tr("Save Image…"));
    connect(m_saveButton, &QToolButton::clicked, this, &RenderViewPanel::saveImage);
    m_settingsButton = iconButton("renderSettings", "cog", tr("Settings…"), tr("Settings…"));
    m_settingsButton->setVisible(false);  // until setSettingsCategory()
    connect(m_settingsButton, &QToolButton::clicked, this, &RenderViewPanel::openSettings);
    // Settings > Color Management's display and view: the image again, and the menu's Default (...).
    usdcc::ui::onSettingsChanged(this, [this](const std::string& key) {
        // A renderer may read its settings' defaults from Settings (§9).
        if (m_setUp && !m_closed) refreshSettingFields();
        if (!isColorManagementKey(key) || key == kColorPickerSpaceKey) return;
        transformLinearImage();
        notifyOptionsChanged();
        Q_EMIT colorTransformChanged();
    });

    row->addWidget(m_renderButton);
    row->addWidget(m_refreshButton);
    row->addLayout(m_extraToolbar);
    row->addStretch(1);
    row->addWidget(m_saveButton);
    row->addWidget(m_settingsButton);

    m_view = new RenderImageView(container);
    m_view->setObjectName(QStringLiteral("renderImage"));
    connect(m_view, &RenderImageView::resized, this, &RenderViewPanel::onResized);
    m_status = new QLabel(container);
    m_status->setObjectName(QStringLiteral("renderStatus"));
    m_status->setContentsMargins(8, 3, 8, 3);

    layout->addWidget(toolbar);
    layout->addWidget(m_view, 1);
    layout->addWidget(m_status);
    setContentWidget(container);

    auto timer = [this](int interval, void (RenderViewPanel::*slot)()) {
        auto* made = new QTimer(this);
        made->setSingleShot(true);
        made->setInterval(interval);
        connect(made, &QTimer::timeout, this, slot);
        return made;
    };
    m_editTimer = timer(kDefaultEditDelayMs, &RenderViewPanel::onEditTimeout);
    m_cameraTimer = timer(kCameraIntervalMs, &RenderViewPanel::sendCamera);
    // A new time, at most this often while the stage plays.
    m_timeTimer = new QTimer(this);
    m_timeTimer->setSingleShot(true);
    m_timeTimer->setInterval(kCameraIntervalMs);
    connect(m_timeTimer, &QTimer::timeout, this, [this]() {
        if (!m_closed && currentStage()) timeChanged(renderTime());
    });
    m_sizeTimer = timer(kResizeDelayMs, &RenderViewPanel::sendSize);

    // Closing the tab only hides a panel: a hidden one doesn't keep rendering.
    connect(this, &ads::CDockWidget::closed, this, [this]() {
        if (isRendering()) m_renderButton->setChecked(false);
    });
    m_viewportConnection = ViewportViewPanel::activeViewportChanged().connect([this]() { onViewportCameraChanged(); });
}

RenderViewPanel::~RenderViewPanel() { closePanel(); }

void RenderViewPanel::finishSetup() {
    m_settingFields = settingsSchema();
    m_setUp = true;
    refreshStageCombo();
    connectStage();
    fillCameras();
    if (const std::optional<QString> problem = setupProblem()) {
        m_view->setMessage(m_settingsCategory.isEmpty() ? *problem
                                                        : tr("%1\n\nSet it in Settings… > %2.").arg(*problem, m_settingsCategory));
    } else {
        m_view->setMessage(currentStage() ? idleMessage() : tr("No stage to render."));
    }
}

void RenderViewPanel::closePanel() {
    if (m_closed) return;
    m_closed = true;
    m_editTimer->stop();
    m_cameraTimer->stop();
    m_sizeTimer->stop();
    m_stageChangedConnection = {};
    m_viewportConnection = {};
    closing();
}

// --- For the renderer ----------------------------------------------------------------

void RenderViewPanel::showImage(const QImage& image) {
    m_linearImage = QImage();  // display colors: nothing to transform again
    m_view->setMessage(QString());
    m_view->setImage(image.copy());
    Q_EMIT imageShown();
    showProgress();
}

void RenderViewPanel::showLinearImage(const QImage& image) {
    if (image.isNull()) return;
    m_linearImage = image.convertToFormat(QImage::Format_RGBA32FPx4);
    if (m_linearImage.constBits() == image.constBits()) m_linearImage = image.copy();  // our own, not the caller's
    transformLinearImage();
}

void RenderViewPanel::setColorView(const std::string& view) {
    if (view == m_colorView) return;
    m_colorView = view;
    transformLinearImage();
    notifyOptionsChanged();
    Q_EMIT colorTransformChanged();
}

void RenderViewPanel::transformLinearImage() {
    if (m_linearImage.isNull()) return;
    if (m_transforming) {
        m_transformAgain = true;
        return;
    }
    m_transforming = true;
    const QImage source = m_linearImage;  // shared, never written: the worker writes a copy
    std::shared_ptr<const ImageTransform> transform = ColorManagement::instance().imageTransform(m_colorView);
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.render", .what = "Applying the view transform"},
        [source, transform]() {
            QImage image = source.copy();
            const int width = image.width();
            // Rows in parallel: OCIO's CPU processor is thread-safe.
            PXR_NS::WorkParallelForN(static_cast<size_t>(image.height()), [&](size_t begin, size_t end) {
                for (size_t y = begin; y < end; ++y) {
                    transform->apply(reinterpret_cast<float*>(image.scanLine(static_cast<int>(y))), static_cast<size_t>(width));
                }
            });
            return image.convertToFormat(QImage::Format_RGBA8888);
        },
        [this](const std::optional<QImage>& shown) {
            m_transforming = false;
            if (shown && !m_linearImage.isNull()) {
                m_view->setMessage(QString());
                m_view->setImage(*shown);
                showProgress();
                Q_EMIT imageShown();
            }
            if (m_transformAgain) {
                m_transformAgain = false;
                transformLinearImage();
            }
        });
}

const QImage& RenderViewPanel::image() const { return m_view->image(); }

void RenderViewPanel::setPresentationWidget(QWidget* widget) { m_view->setPresentationWidget(widget); }

void RenderViewPanel::showPresentedFrame(const QSize& size) {
    m_presentedSize = size;
    if (size.isEmpty()) m_readBack = QImage();
    m_view->setMessage({});
    showProgress();
}

void RenderViewPanel::showReadBackImage(const QImage& image) {
    m_readBack = image;
    Q_EMIT imageShown();
}

void RenderViewPanel::addImageReader() {
    ++m_imageReaders;
    Q_EMIT imageReadersChanged();
}

void RenderViewPanel::removeImageReader() {
    if (m_imageReaders == 0) return;
    if (--m_imageReaders == 0) m_readBack = QImage();
    Q_EMIT imageReadersChanged();
}

void RenderViewPanel::setState(const QString& state) {
    m_state = state;
    showProgress();
}

void RenderViewPanel::showMessage(const QString& message) { m_view->setMessage(message); }

void RenderViewPanel::reportError(const QString& message, bool fatal) {
    setStatus(message);
    if (fatal) {
        setRendering(false);
        m_view->setMessage(tr("%1\n\nThe Log panel has more.").arg(message));
    }
}

void RenderViewPanel::setRendering(bool on) {
    const QSignalBlocker blocker(m_renderButton);
    m_renderButton->setChecked(on);
    showRenderButton(on);
}

void RenderViewPanel::showRenderButton(bool rendering) {
    m_renderButton->setIcon(usdcc::ui::theme::icon(rendering ? QStringLiteral(":/usdcc/theme/stop.png") : QStringLiteral(":/usdcc/theme/play.png")));
    m_renderButton->setText(rendering ? tr("Stop") : tr("Render"));
    m_renderButton->setToolTip(rendering ? tr("Stop rendering") : tr("Render"));
}

bool RenderViewPanel::isRendering() const { return m_renderButton->isChecked(); }

void RenderViewPanel::setEditDelay(int ms) { m_editTimer->setInterval(std::max(0, ms)); }

int RenderViewPanel::editDelay() const { return m_editTimer->interval(); }

bool RenderViewPanel::updatesOnEdits() const { return m_liveCheck->isChecked(); }

QSize RenderViewPanel::renderSize() const {
    const int index = std::clamp(m_resolutionCombo->currentIndex(), 0, int(std::size(kResolutions)) - 1);
    const RenderResolution& resolution = kResolutions[index];
    double width = resolution.size.width();
    double height = resolution.size.height();
    if (resolution.scale > 0.0) {
        const double ratio = m_view->devicePixelRatioF() * resolution.scale;
        width = m_view->width() * ratio;
        height = m_view->height() * ratio;
    }
    // A squashed panel, mid-layout, can be very thin: keep it a size renderers take.
    const double shrink = std::min(1.0, kMaxImageSize / std::max({width, height, 1.0}));
    return QSize(std::max(16, int(width * shrink)), std::max(16, int(height * shrink)));
}

RenderCamera RenderViewPanel::currentCamera() const {
    const QSize size = renderSize();
    const double aspect = double(size.width()) / std::max(1, size.height());
    const StageRefPtr& stage = currentStage();
    const QString source = m_cameraCombo->currentData().toString();
    if (source == "local" && m_localCamera) return m_localCamera->atAspect(aspect);
    if (source != kViewportCamera && stage) {
        const PXR_NS::UsdPrim prim = stage->usdStage()->GetPrimAtPath(PXR_NS::SdfPath(source.toStdString()));
        if (std::optional<RenderCamera> camera = primRenderCamera(prim, aspect, PXR_NS::UsdTimeCode(renderTime()))) {
            return *camera;
        }
    }
    if (ViewportViewPanel* viewport = ViewportViewPanel::activeViewport(); viewport && stage && viewport->currentStage() == stage) {
        return viewportRenderCamera(*viewport).atAspect(aspect);
    }
    if (m_camera) return m_camera->atAspect(aspect);
    // No viewport on this stage: back from the origin, as a new viewport starts.
    RenderCamera camera;
    camera.cameraToWorld.SetTranslate(PXR_NS::GfVec3d(0.0, 0.0, 10.0));
    camera.fovY = HydraViewportWindow::verticalFieldOfView();
    return camera.atAspect(aspect);
}

void RenderViewPanel::setLocalCamera(const RenderCamera& camera) {
    m_localCamera = camera;
    m_localCamera->prim = {};
    {
        const QSignalBlocker blocker(m_cameraCombo);
        int index = m_cameraCombo->findData(QStringLiteral("local"));
        if (index < 0) {
            m_cameraCombo->addItem(tr("Free Camera"), QStringLiteral("local"));
            index = m_cameraCombo->count() - 1;
        }
        m_cameraCombo->setCurrentIndex(index);
    }
    if (!m_cameraTimer->isActive()) m_cameraTimer->start();
}

bool RenderViewPanel::usesLocalCamera() const { return m_cameraCombo->currentData().toString() == "local"; }

void RenderViewPanel::setRendererName(const QString& name) {
    const bool showingIdle = m_view->message() == idleMessage();
    m_rendererName = name;
    if (showingIdle) m_view->setMessage(idleMessage());
}

void RenderViewPanel::setSettingsCategory(const QString& category) {
    m_settingsCategory = category;
    m_settingsButton->setVisible(!category.isEmpty());
    m_settingsButton->setToolTip(tr("The %1 settings").arg(category));
}

void RenderViewPanel::stageEdited(const StageChanges&) { reload(); }

// --- The renderer's settings (§9) ----------------------------------------------------

void RenderViewPanel::settingsChanged(const SettingValues&, const std::vector<PXR_NS::TfToken>&) {
    if (currentStage()) reload();
}

const usdcc::render::RenderSettingField* RenderViewPanel::settingField(const PXR_NS::TfToken& key) const {
    for (const usdcc::render::RenderSettingField& field : m_settingFields) {
        if (field.rendererKey == key) return &field;
    }
    return nullptr;
}

RenderViewPanel::SettingValues RenderViewPanel::settingValues() const {
    SettingValues values;
    for (const usdcc::render::RenderSettingField& field : m_settingFields) {
        const auto set = m_settingOverrides.find(field.rendererKey);
        std::optional<PXR_NS::VtValue> value;
        if (set != m_settingOverrides.end()) value = usdcc::render::fieldValueOf(field, set->second);
        values[field.rendererKey] = value ? *value : field.defaultValue;
    }
    return values;
}

void RenderViewPanel::tellSettingsChanged(const SettingValues& before) {
    if (!m_setUp || m_closed) return;
    const SettingValues after = settingValues();
    std::vector<PXR_NS::TfToken> changed;
    for (const auto& [key, value] : after) {
        const auto old = before.find(key);
        if (old == before.end() || old->second != value) changed.push_back(key);
    }
    if (!changed.empty()) settingsChanged(after, changed);
}

bool RenderViewPanel::setSetting(const PXR_NS::TfToken& key, const PXR_NS::VtValue& value) {
    const usdcc::render::RenderSettingField* field = settingField(key);
    if (!field) return false;
    const SettingValues before = settingValues();
    if (value.IsEmpty()) {
        m_settingOverrides.erase(key);
    } else {
        const std::optional<PXR_NS::VtValue> converted = usdcc::render::fieldValueOf(*field, value);
        if (!converted) return false;
        m_settingOverrides[key] = *converted;
    }
    tellSettingsChanged(before);
    return true;
}

void RenderViewPanel::setSettingOverrides(const SettingValues& values) {
    const SettingValues before = settingValues();
    m_settingOverrides.clear();
    for (const auto& [key, value] : values) {
        if (value.IsEmpty()) continue;
        if (const usdcc::render::RenderSettingField* field = settingField(key)) {
            if (const std::optional<PXR_NS::VtValue> converted = usdcc::render::fieldValueOf(*field, value)) {
                m_settingOverrides[key] = *converted;
            }
        } else {
            m_settingOverrides[key] = value;  // a renderer that doesn't list it now: kept for the next save
        }
    }
    tellSettingsChanged(before);
    notifyOptionsChanged();  // a pinned form shows them
}

void RenderViewPanel::refreshSettingFields() {
    const SettingValues before = settingValues();
    std::vector<usdcc::render::RenderSettingField> fields = settingsSchema();
    const auto sameFields = [&fields, this]() {
        if (fields.size() != m_settingFields.size()) return false;
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto& a = fields[i];
            const auto& b = m_settingFields[i];
            if (a.rendererKey != b.rendererKey || a.attribute != b.attribute || a.type != b.type || a.label != b.label ||
                a.defaultValue != b.defaultValue || a.choices != b.choices || a.hasRange != b.hasRange ||
                a.minimum != b.minimum || a.maximum != b.maximum || a.group != b.group || a.help != b.help) {
                return false;
            }
        }
        return true;
    };
    if (sameFields()) return;
    m_settingFields = std::move(fields);
    // A value set for a field that is listed again, but no longer fits it, goes.
    for (auto it = m_settingOverrides.begin(); it != m_settingOverrides.end();) {
        const usdcc::render::RenderSettingField* field = settingField(it->first);
        if (field && !usdcc::render::fieldValueOf(*field, it->second)) {
            it = m_settingOverrides.erase(it);
        } else {
            ++it;
        }
    }
    tellSettingsChanged(before);
    notifyOptionsChanged();
}

void RenderViewPanel::addSettingsMenu(QMenu* menu) {
    if (m_settingFields.empty()) return;
    menu->addSeparator();
    QMenu* submenu = menu->addMenu(tr("Render Settings"));
    submenu->setObjectName(QStringLiteral("renderSettingsMenu"));
    auto* action = new QWidgetAction(submenu);
    auto* form = new usdcc::render::RenderSettingsForm();
    form->setObjectName(QStringLiteral("renderSettingsForm"));
    QPointer<usdcc::render::RenderSettingsForm> guard(form);
    form->setResetToolTip(tr("Back to the default"));
    form->setCurrent([this](const usdcc::render::RenderSettingField& field) {
        const SettingValues values = settingValues();
        const auto value = values.find(field.rendererKey);
        return std::make_pair(m_settingOverrides.count(field.rendererKey) > 0,
                              value == values.end() ? field.defaultValue : value->second);
    });
    // An edit isn't a change of options: a pinned form keeps its focus and isn't built again.
    form->setEdited([this, guard](const usdcc::render::RenderSettingField& field, const PXR_NS::VtValue& value) {
        setSetting(field.rendererKey, value);
        if (guard) guard->refresh();
    });
    form->setReset([this, guard](const usdcc::render::RenderSettingField& field) {
        resetSetting(field.rendererKey);
        if (guard) guard->refresh();
    });
    form->setFields(m_settingFields);
    action->setDefaultWidget(form);
    submenu->addAction(action);
    submenu->addSeparator();
    QAction* resetAll = submenu->addAction(tr("Reset All"));
    resetAll->setObjectName(QStringLiteral("renderSettingsResetAll"));
    resetAll->setToolTip(tr("Every setting back to its default"));
    bool anySet = false;
    for (const usdcc::render::RenderSettingField& field : m_settingFields) anySet |= m_settingOverrides.count(field.rendererKey) > 0;
    resetAll->setEnabled(anySet);
    connect(resetAll, &QAction::triggered, this, [this]() {
        SettingValues kept;
        for (const auto& [key, value] : m_settingOverrides) {
            if (!settingField(key)) kept[key] = value;
        }
        setSettingOverrides(kept);
    });
    const StageRefPtr stage = currentStage();
    const PXR_NS::SdfPath target = stage ? usdcc::render::defaultRenderSettings(stage->usdStage()) : PXR_NS::SdfPath();
    QAction* load = submenu->addAction(tr("Load from Stage"));
    load->setObjectName(QStringLiteral("renderSettingsLoadFromStage"));
    load->setToolTip(target.IsEmpty() ? tr("The stage has no RenderSettings prim to load from")
                                      : tr("Takes the settings %1 has; the others go back to their defaults")
                                            .arg(QString::fromStdString(target.GetString())));
    load->setEnabled(!target.IsEmpty());
    connect(load, &QAction::triggered, this, [this]() { loadSettingsFromStage(); });
    QAction* save = submenu->addAction(tr("Save to Stage"));
    save->setObjectName(QStringLiteral("renderSettingsSaveToStage"));
    save->setToolTip(target.IsEmpty() ? tr("Writes the settings set here onto a new RenderSettings prim, for final renders")
                                      : tr("Writes the settings set here onto %1, for final renders")
                                            .arg(QString::fromStdString(target.GetString())));
    save->setEnabled(anySet && stage);
    connect(save, &QAction::triggered, this, [this]() { saveSettingsToStage(); });
}

bool RenderViewPanel::saveSettingsToStage() {
    const StageRefPtr stage = currentStage();
    if (!stage) return false;
    std::vector<std::pair<const usdcc::render::RenderSettingField*, PXR_NS::VtValue>> values;
    for (const usdcc::render::RenderSettingField& field : m_settingFields) {
        const auto set = m_settingOverrides.find(field.rendererKey);
        if (set == m_settingOverrides.end()) continue;
        if (std::optional<PXR_NS::VtValue> value = usdcc::render::fieldValueOf(field, set->second)) values.emplace_back(&field, *value);
    }
    if (values.empty()) return false;
    const auto edit = [&stage, &values]() {
        const PXR_NS::UsdStagePtr usdStage = stage->usdStage();
        PXR_NS::SdfPath path = usdcc::render::defaultRenderSettings(usdStage);
        if (path.IsEmpty()) path = usdcc::render::createRenderSettings(usdStage);
        const PXR_NS::UsdPrim prim = path.IsEmpty() ? PXR_NS::UsdPrim() : usdStage->GetPrimAtPath(path);
        if (!prim) return false;
        for (const auto& [field, value] : values) {
            if (!usdcc::render::setFieldValue(prim, *field, value)) return false;
            // A setting other renderers have too: for them, as its role
            // (docs/done/FINAL_RENDER.md §2.2).
            if (!usdcc::render::setRoleValue(prim, *field, value)) return false;
        }
        return true;
    };
    const QString description = tr("Save %1 Settings to Stage").arg(m_rendererName.isEmpty() ? tr("Render") : m_rendererName);
    bool saved = false;
    if (m_undo) {
        saved = m_undo->apply(stage, description, edit);
    } else {
        saved = edit();
    }
    if (!saved) {
        USDCC_LOG_WARNING("usdcc.render", "Couldn't save the render settings to {}", stage->usdStage()->GetRootLayer()->GetIdentifier());
        reportError(tr("Couldn't save the render settings to the stage"), false);
    }
    return saved;
}

bool RenderViewPanel::loadSettingsFromStage(std::vector<std::string>* skipped) {
    if (skipped) skipped->clear();
    const StageRefPtr stage = currentStage();
    if (!stage) return false;
    const PXR_NS::UsdStagePtr usdStage = stage->usdStage();
    const PXR_NS::SdfPath path = usdcc::render::defaultRenderSettings(usdStage);
    const PXR_NS::UsdPrim prim = path.IsEmpty() ? PXR_NS::UsdPrim() : usdStage->GetPrimAtPath(path);
    if (!prim) return false;
    SettingValues loaded;
    for (const auto& [key, value] : m_settingOverrides) {
        if (!settingField(key)) loaded[key] = value;  // a renderer that doesn't list it now: kept
    }
    QStringList refused;
    for (const usdcc::render::RenderSettingField& field : m_settingFields) {
        // The renderer's own attribute, else its role's, which another renderer may have saved.
        const PXR_NS::VtValue authored = usdcc::render::fieldOrRoleValue(prim, field);
        if (authored.IsEmpty()) continue;
        if (std::optional<PXR_NS::VtValue> value = usdcc::render::fieldValueOf(field, authored)) {
            loaded[field.rendererKey] = *value;
        } else {
            refused << QString::fromStdString(field.attribute);
            if (skipped) skipped->push_back(field.attribute);
        }
    }
    setSettingOverrides(loaded);
    if (!refused.isEmpty()) {
        USDCC_LOG_WARNING("usdcc.render", "Not loaded from {}, as they don't fit: {}", path.GetString(),
                          refused.join(QStringLiteral(", ")).toStdString());
        reportError(tr("Not loaded from %1, as they don't fit: %2")
                        .arg(QString::fromStdString(path.GetString()), refused.join(QStringLiteral(", "))),
                    false);
    }
    return true;
}

// --- The view panel's own calls ------------------------------------------------------

void RenderViewPanel::populateOptionsMenu(QMenu* menu) {
    // A combo box's items as a submenu of choices, the current one checked.
    const auto choices = [menu](const QString& title, QComboBox* combo) {
        QMenu* submenu = menu->addMenu(title);
        auto* group = new QActionGroup(submenu);
        for (int i = 0; i < combo->count(); ++i) {
            QAction* action = submenu->addAction(combo->itemText(i));
            action->setCheckable(true);
            action->setChecked(i == combo->currentIndex());
            group->addAction(action);
            QObject::connect(action, &QAction::triggered, combo, [combo, i]() { combo->setCurrentIndex(i); });
        }
    };
    choices(tr("Camera"), m_cameraCombo);
    choices(tr("Resolution"), m_resolutionCombo);

    // The view transform (docs/done/COLOR_MANAGEMENT.md §3.3), as the viewport's options have it.
    QMenu* viewMenu = menu->addMenu(tr("View Transform"));
    viewMenu->setObjectName(QStringLiteral("colorViewMenu"));
    auto* viewGroup = new QActionGroup(viewMenu);
    const ColorManagement& color = ColorManagement::instance();
    const DisplayView settingsTarget = color.displayView();
    const auto addView = [this, viewMenu, viewGroup](const QString& text, const std::string& view) {
        QAction* action = viewMenu->addAction(text);
        action->setObjectName(view.empty() ? QStringLiteral("colorView_default")
                                           : QStringLiteral("colorView_%1").arg(QString::fromStdString(view)));
        action->setCheckable(true);
        action->setChecked(m_colorView == view);
        viewGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, view]() { setColorView(view); });
    };
    addView(tr("Default (%1)").arg(color.available() ? QString::fromStdString(settingsTarget.view) : tr("sRGB")), {});
    viewMenu->addSeparator();
    const std::vector<std::string> views =
        color.available() ? color.views(settingsTarget.display) : std::vector<std::string>{kRawView};
    for (const std::string& view : views) addView(QString::fromStdString(view), view);
    QAction* live = menu->addAction(tr("Update on Edits"));
    live->setCheckable(true);
    live->setChecked(m_liveCheck->isChecked());
    live->setToolTip(m_liveCheck->toolTip());
    connect(live, &QAction::toggled, m_liveCheck, &QCheckBox::setChecked);

    const int before = int(menu->actions().size());
    menu->addSeparator();
    populateRendererOptions(menu);
    if (int(menu->actions().size()) == before + 1) menu->removeAction(menu->actions().last());  // nothing came
    addSettingsMenu(menu);

    if (!m_settingsCategory.isEmpty()) {
        menu->addSeparator();
        menu->addAction(tr("%1 Settings…").arg(m_settingsCategory), this, &RenderViewPanel::openSettings);
    }
}

QJsonObject RenderViewPanel::saveSessionState() const {
    QJsonObject state;
    if (!m_colorView.empty()) state.insert(QStringLiteral("colorView"), QString::fromStdString(m_colorView));
    QJsonObject settings;
    for (const auto& [key, value] : m_settingOverrides) {
        const QJsonValue json = settingJson(value);
        if (!json.isNull() && !json.isUndefined()) settings.insert(QString::fromStdString(key.GetString()), json);
    }
    if (!settings.isEmpty()) state.insert(QStringLiteral("renderSettings"), settings);
    return state;
}

void RenderViewPanel::restoreSessionState(const QJsonObject& state) {
    const QJsonValue view = state.value(QStringLiteral("colorView"));
    setColorView(view.isString() ? view.toString().toStdString() : std::string());
    SettingValues values;
    const QJsonObject settings = state.value(QStringLiteral("renderSettings")).toObject();
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        PXR_NS::VtValue value = settingValue(it.value());
        if (!value.IsEmpty()) values[PXR_NS::TfToken(it.key().toStdString())] = std::move(value);
    }
    setSettingOverrides(values);
}

void RenderViewPanel::onStageChanged(const StageRefPtr& stage) {
    m_localCamera.reset();
    if (!m_setUp || m_closed) return;
    connectStage();
    fillCameras();
    m_pendingChanges = {};
    m_editTimer->stop();
    if (!stage) {
        m_renderButton->setChecked(false);  // stopRender()
        m_view->setMessage(tr("No stage to render."));
        return;
    }
    if (m_view->message() == tr("No stage to render.")) m_view->setMessage(idleMessage());
    onRefresh();
}

// --- What happens --------------------------------------------------------------------

void RenderViewPanel::onRenderToggled(bool on) {
    showRenderButton(on);
    if (!on) {
        stopRender();
        return;
    }
    std::optional<QString> problem = setupProblem();
    if (!problem && !currentStage()) problem = tr("No stage to render.");
    if (problem) {
        m_view->setMessage(*problem);
        setStatus(*problem);
        setRendering(false);
        return;
    }
    m_clock.start();
    startRender();
}

void RenderViewPanel::onRefresh() {
    if (!currentStage()) return;
    m_size = renderSize();
    m_camera = currentCamera();
    m_clock.start();
    reload();
}

void RenderViewPanel::connectStage() {
    m_stageChangedConnection = {};
    m_timeConnection = {};
    m_animated.reset();
    if (const StageRefPtr& stage = currentStage()) {
        m_stageChangedConnection =
            stage->changed.connect([this](const StageChanges& changes) { onStageObjectsChanged(changes); });
        m_timeConnection = stage->timeChanged.connect([this](double) {
            if (!m_closed && !m_timeTimer->isActive()) m_timeTimer->start();
        });
    }
}

double RenderViewPanel::renderTime() const {
    const StageRefPtr& stage = currentStage();
    return stage ? stage->time() : 0.0;
}

bool RenderViewPanel::stageIsAnimated() {
    if (m_animated) return *m_animated;
    bool animated = false;
    if (const StageRefPtr& stage = currentStage()) {
        for (const PXR_NS::UsdPrim& prim : stage->usdStage()->Traverse()) {
            for (const PXR_NS::UsdAttribute& attribute : prim.GetAttributes()) {
                if (attribute.ValueMightBeTimeVarying()) {
                    animated = true;
                    break;
                }
            }
            if (animated) break;
        }
    }
    m_animated = animated;
    return animated;
}

void RenderViewPanel::timeChanged(double) {
    if (m_cameraCombo->currentData().toString() != kViewportCamera && !usesLocalCamera()) cameraChanged(currentCamera());
    if (updatesOnEdits() && stageIsAnimated()) reload();
}

void RenderViewPanel::onStageObjectsChanged(const StageChanges& changes) {
    // Inside USD's change notice: only note it, the timers act afterwards.
    if (m_closed) return;
    m_animated.reset();
    if (!changes.resyncedPaths.empty()) {
        QTimer::singleShot(0, this, [this]() { fillCameras(); });
    }
    if (!m_liveCheck->isChecked()) return;
    appendPaths(m_pendingChanges.resyncedPaths, changes.resyncedPaths);
    // A path is value-only in what is gathered when every change gathered so far said so:
    // a renderer may then take the new value as it is (RTX's live edits).
    const auto contains = [](const std::vector<PXR_NS::SdfPath>& paths, const PXR_NS::SdfPath& path) {
        return std::find(paths.begin(), paths.end(), path) != paths.end();
    };
    std::vector<PXR_NS::SdfPath> valueOnly;
    for (const PXR_NS::SdfPath& path : m_pendingChanges.changedValueOnlyPaths) {
        if (!contains(changes.changedInfoOnlyPaths, path) || changes.valueOnly(path)) valueOnly.push_back(path);
    }
    for (const PXR_NS::SdfPath& path : changes.changedValueOnlyPaths) {
        // Changed before in some other way: not value-only.
        if (!contains(m_pendingChanges.changedInfoOnlyPaths, path)) valueOnly.push_back(path);
    }
    m_pendingChanges.changedValueOnlyPaths = std::move(valueOnly);
    appendPaths(m_pendingChanges.changedInfoOnlyPaths, changes.changedInfoOnlyPaths);
    m_editTimer->start();
}

void RenderViewPanel::onEditTimeout() {
    StageChanges changes = std::exchange(m_pendingChanges, {});
    if (!currentStage() || m_closed) return;
    m_size = renderSize();
    m_camera = currentCamera();
    m_clock.start();
    stageEdited(changes);
}

void RenderViewPanel::onViewportCameraChanged() {
    if (m_closed || m_cameraCombo->currentData().toString() != kViewportCamera) return;
    ViewportViewPanel* viewport = ViewportViewPanel::activeViewport();
    if (!viewport || !currentStage() || viewport->currentStage() != currentStage()) return;
    if (!m_cameraTimer->isActive()) m_cameraTimer->start();
}

void RenderViewPanel::onResized() {
    const int index = m_resolutionCombo->currentIndex();
    if (index >= 0 && index < int(std::size(kResolutions)) && kResolutions[index].scale > 0.0) m_sizeTimer->start();
}

void RenderViewPanel::sendCamera() {
    if (m_closed || !m_setUp) return;
    m_camera = currentCamera();
    m_clock.start();
    cameraChanged(*m_camera);
}

void RenderViewPanel::sendSize() {
    if (m_closed || !m_setUp) return;
    const QSize size = renderSize();
    if (size == m_size) return;
    m_size = size;
    sizeChanged(size);
    sendCamera();  // the field of view follows the aspect ratio
}

void RenderViewPanel::fillCameras() {
    if (m_closed) return;
    const QString current = m_cameraCombo->currentData().toString();
    int index = -1;
    {
        const QSignalBlocker blocker(m_cameraCombo);
        m_cameraCombo->clear();
        m_cameraCombo->addItem(tr("Viewport Camera"), kViewportCamera);
        if (m_localCamera) m_cameraCombo->addItem(tr("Free Camera"), QStringLiteral("local"));
        for (const PXR_NS::SdfPath& path : cameraPrims(currentStage())) {
            m_cameraCombo->addItem(QString::fromStdString(path.GetName()), QString::fromStdString(path.GetString()));
        }
        index = m_cameraCombo->findData(current);
        m_cameraCombo->setCurrentIndex(std::max(0, index));
    }
    if (index < 0 && current != kViewportCamera && !current.isEmpty()) sendCamera();  // its camera went away
    notifyOptionsChanged();  // the Camera menu's entries
}

void RenderViewPanel::saveImage() {
    if (m_view->image().isNull() && !m_presentedSize.isValid()) return;
    QString filters = tr("PNG (*.png);;JPEG (*.jpg);;TIFF (*.tif)");
    // The renderer's linear values, without the view transform (docs/done/COLOR_MANAGEMENT.md §6).
    if (linearExrAvailable()) filters += tr(";;OpenEXR, linear (*.exr)");
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Image"), QStringLiteral("render.png"), filters);
    if (!path.isEmpty()) saveRenderedImage(path);
}

static bool isExrPath(const QString& path) { return path.endsWith(QStringLiteral(".exr"), Qt::CaseInsensitive); }

void RenderViewPanel::saveRenderedImage(const QString& path) {
    if (isExrPath(path)) {
        std::string error;
        if (m_linearImage.isNull()) {
            error = "there's no linear image: the renderer shows display colors";
        } else {
            writeLinearExr(path.toStdString(), reinterpret_cast<const float*>(m_linearImage.constBits()),
                           m_linearImage.width(), m_linearImage.height(), &error,
                           size_t(m_linearImage.bytesPerLine()) / sizeof(float));
        }
        if (!error.empty()) {
            USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.render", "Could not save {}: {}.", path.toStdString(),
                            error);
        }
        return;
    }
    if (!m_view->image().save(path)) {
        USDCC_LOG_TOAST(usdcc::core::LogLevel::Error, "usdcc.render", "Could not save {}.", path.toStdString());
    }
}

void RenderViewPanel::openSettings() {
    if (m_settingsCategory.isEmpty()) return;
    usdcc::ui::SettingsDialog::showDialog(window())->showCategory(m_settingsCategory);
}

void RenderViewPanel::showProgress() {
    QStringList parts{m_state.isEmpty() ? tr("Rendering") : m_state};
    if (m_clock.isValid()) parts << tr("%1 s").arg(m_clock.elapsed() / 1000.0, 0, 'f', 1);
    const QSize size = m_presentedSize.isValid() ? m_presentedSize : m_view->image().size();
    if (size.isValid()) parts << tr("%1 × %2").arg(size.width()).arg(size.height());
    setStatus(parts.join(QStringLiteral(" · ")));
}

void RenderViewPanel::setStatus(const QString& text) { m_status->setText(text); }

QString RenderViewPanel::idleMessage() const {
    return m_rendererName.isEmpty() ? tr("Press Render to render the stage.")
                                    : tr("Press Render to render the stage with %1.").arg(m_rendererName);
}

}  // namespace usdcc::usd
