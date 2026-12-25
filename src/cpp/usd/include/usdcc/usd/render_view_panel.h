#pragma once

#include "usdcc/core/export.h"

#include "usdcc/core/signal.h"
#include "usdcc/usd/render_camera.h"
#include "usdcc/usd/render/final_renderer.h"
#include "usdcc/ui/view_panel.h"
#include "usdcc/usd/stage.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/prim.h>

#include <QElapsedTimer>
#include <QImage>
#include <QSize>
#include <QString>
#include <QWidget>

#include <map>
#include <optional>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QTimer;
class QToolButton;

namespace usdcc::usd {

class StageManager;
class UndoManager;
class ViewportViewPanel;

// The camera of `viewport`, at the viewport's own aspect ratio.
USDCC_USD_UI_API RenderCamera viewportRenderCamera(const ViewportViewPanel& viewport);
// The paths of `stage`'s UsdGeomCamera prims, in the order they appear.
USDCC_USD_UI_API std::vector<PXR_NS::SdfPath> cameraPrims(const StageRefPtr& stage);

// The image area: the rendered image scaled to fit, or a message.
class USDCC_USD_UI_API RenderImageView : public QWidget {
    Q_OBJECT

public:
    explicit RenderImageView(QWidget* parent = nullptr);

    const QImage& image() const { return m_image; }
    void setImage(QImage image);
    const QString& message() const { return m_message; }
    void setMessage(const QString& message);
    // Optional native surface, owned by this view. Messages cover it until a
    // renderer explicitly publishes a frame; ordinary QImage users are unchanged.
    void setPresentationWidget(QWidget* widget);

Q_SIGNALS:
    void resized();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    QImage m_image;
    QString m_message;
    QWidget* m_presentation = nullptr;
};

// A view panel that shows its stage rendered by a renderer that isn't Hydra's,
// such as native RTX or V-Ray in a helper process (docs/done/RENDER_VIEW_PANEL.md). This
// class is the renderer-independent part: the toolbar's icons (Render/Stop, Refresh,
// Save Image, Settings), the options menu (Camera, Resolution, Update on Edits, then
// the renderer's own options), the image, the status line, and following the camera,
// the panel's size and the stage's edits. A subclass
// does the rendering through the hooks below and hands back images with
// showImage(). ScriptedRenderViewPanel is the subclass for renderers written in
// Python (usdcc.ui.RenderViewPanel).
//
// A subclass ends its constructor with finishSetup(), which calls hooks (they
// can't be called from this constructor).
class USDCC_USD_UI_API RenderViewPanel : public usdcc::ui::ViewPanel {
    Q_OBJECT

public:
    // Camera moves come as fast as the mouse; the renderer hears of them at most
    // this often (ms).
    static constexpr int kCameraIntervalMs = 30;
    // After a resize stops (ms).
    static constexpr int kResizeDelayMs = 150;
    static constexpr int kDefaultEditDelayMs = 500;
    // The longest side of an image, in pixels.
    static constexpr int kMaxImageSize = 8192;

    RenderViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title, QWidget* parent = nullptr);
    ~RenderViewPanel() override;

    // --- For the renderer ------------------------------------------------------------

    // Shows a rendered image (copied), as it is: already display colors.
    void showImage(const QImage& image);
    // Shows a rendered image in the working space's linear values: a float format
    // (Format_RGBA32FPx4, RGBA16FPx4, ...). The panel keeps it and shows it through
    // the view transform (docs/done/COLOR_MANAGEMENT.md §6), on a worker thread; image()
    // is the result, once it's there. A newer image replaces one still waiting.
    void showLinearImage(const QImage& image);
    const QImage& image() const;
    // The last linear image, or a null one when the renderer shows display colors.
    const QImage& linearImage() const { return m_linearImage; }

    // The OCIO view this panel shows with: "" for Settings > Color Management's
    // (docs/done/COLOR_MANAGEMENT.md §3.3). In its options menu, View Transform; kept in
    // sessions. colorTransformChanged() follows it, and the settings.
    const std::string& colorView() const { return m_colorView; }
    void setColorView(const std::string& view);
    // {"colorView": name} when it has one. A subclass with state of its own adds to it.
    QJsonObject saveSessionState() const override;
    void restoreSessionState(const QJsonObject& state) override;
    void setPresentationWidget(QWidget* widget);
    // A frame the renderer presented on its own (RTX): the image area shows its window. No
    // imageShown(): there is no picture here for currentImage() to give, unless the renderer
    // reads it back (showReadBackImage()). An empty size clears what was read back.
    void showPresentedFrame(const QSize& size);
    // A presented frame read back for the image's readers, in display colors: currentImage()
    // gives it from now on, and imageShown() says so.
    void showReadBackImage(const QImage& image);
    // What the renderer is doing, for the status line: "Rendering", "Done", ...
    void setState(const QString& state);
    // A message in the image area instead of the image; empty shows the image.
    void showMessage(const QString& message);
    // An error: in the status line, and in the image area. A fatal one also stops
    // rendering (Render is unchecked without calling stopRender()). Logging and
    // toasts are the renderer's: it knows its log's name.
    void reportError(const QString& message, bool fatal);
    // Checks or unchecks Render without calling startRender()/stopRender(), for
    // when the renderer stopped by itself.
    void setRendering(bool on);
    bool isRendering() const;
    // How long after the last edit stageEdited() is called (ms).
    void setEditDelay(int ms);
    int editDelay() const;
    // What the image is seen through now, at renderSize()'s aspect ratio. A camera prim is
    // read at renderTime().
    RenderCamera currentCamera() const;
    // The time it renders (docs/done/ANIMATION.md phase 5): the stage's, as the timeline shows
    // it. A renderer renders the stage as it is then.
    double renderTime() const;
    // Whether anything on the stage is animated: when nothing is, a new time changes
    // nothing to render. Worked out again after an edit.
    bool stageIsAnimated();
    // Renderer-local viewing camera. Adds/selects Free Camera without authoring
    // a scene camera; normal viewport/prim choices remain available.
    void setLocalCamera(const RenderCamera& camera);
    bool usesLocalCamera() const;
    // The image's size in pixels, from the Resolution choice and the panel's size.
    QSize renderSize() const;
    // Where a renderer adds its own toolbar buttons, after Render and Refresh. Keep
    // the toolbar to icons (usdcc::ui::PanelIconButton); choices belong in the options
    // menu (populateRendererOptions()).
    QHBoxLayout* extraToolbarLayout() const { return m_extraToolbar; }
    // The renderer's name, in "Press Render to render the stage with %1."
    void setRendererName(const QString& name);
    // The Settings dialog's category Settings… opens; empty hides the button.
    void setSettingsCategory(const QString& category);

    // Whether this renders again after edits (the Update on Edits check box).
    bool updatesOnEdits() const;

    // --- The renderer's settings (docs/done/RENDER_VIEW_PANEL.md §9) -------------------------
    // What settingsSchema() lists, in final renders' shape, each with this panel's own value or
    // else its default. Shown in the options menu's Render Settings, kept in sessions; Duplicate
    // copies them (setSettingOverrides()). Keyed by RenderSettingField::rendererKey.
    using SettingValues = std::map<PXR_NS::TfToken, PXR_NS::VtValue>;
    const std::vector<usdcc::render::RenderSettingField>& settingFields() const { return m_settingFields; }
    // Every listed field's value, in the field's own type: the panel's, else the default.
    SettingValues settingValues() const;
    // The values set in this panel. A key the renderer doesn't list now is kept, as it was set.
    const SettingValues& settingOverrides() const { return m_settingOverrides; }
    // Sets a listed field's value, converted to its type (render::fieldValueOf()); an empty value
    // goes back to the default. False, and nothing changes, for a key that isn't listed or a value
    // that doesn't fit (another type, out of range, not a choice). settingsChanged() follows a
    // change of what the renderer gets.
    bool setSetting(const PXR_NS::TfToken& key, const PXR_NS::VtValue& value);
    bool resetSetting(const PXR_NS::TfToken& key) { return setSetting(key, PXR_NS::VtValue()); }
    // Replaces all of the panel's values (Duplicate, a session): settingsChanged() once, for what
    // changed. A value that doesn't fit its field is dropped.
    void setSettingOverrides(const SettingValues& values);
    // Asks settingsSchema() again, as a change of Settings does (a default read from Settings).
    // settingsChanged() follows for each value that moved with it.
    void refreshSettingFields();

    // The app's undo history, for edits this panel makes to its stage (saveSettingsToStage()).
    // Set by whoever makes the panel; Duplicate copies it. Without one, edits aren't undoable.
    void setUndoManager(UndoManager* undo) { m_undo = undo; }
    UndoManager* undoManager() const { return m_undo; }
    // The options menu's Save to Stage (§9): writes the values set in this panel
    // (settingOverrides() of listed fields) onto the stage's RenderSettings prim
    // (render::defaultRenderSettings()), as the attributes final renders read, making one
    // (render::createRenderSettings()) when the stage has none. One undo step. Attributes of
    // fields left at their default aren't touched. False when there's no stage, nothing is set,
    // or a value couldn't be written (with an undo manager, nothing is then).
    bool saveSettingsToStage();
    // The options menu's Load from Stage (§9), the other way: the panel's values become what the
    // stage's RenderSettings prim (render::defaultRenderSettings()) has. A field the prim has a
    // value for is set to it; a field it hasn't goes back to its default; a value set for a key the
    // renderer doesn't list now is kept. One settingsChanged(), for what changed. A prim value that
    // doesn't fit its field (out of range, not a choice, another kind) is skipped: its field goes
    // back to its default, the panel shows an error naming it, and `skipped` gets its attribute.
    // The stage isn't changed. False when there's no stage or it has no RenderSettings prim.
    bool loadSettingsFromStage(std::vector<std::string>* skipped = nullptr);

    // The picture shown now, in display colors, for those who send it elsewhere (a viewport
    // broadcast, docs/done/VIEWPORT_BROADCAST.md phase 5). image(); for a renderer that presents
    // on its own (RTX), what it read back last, or a null image.
    virtual QImage currentImage() const { return m_readBack.isNull() ? image() : m_readBack; }

    // Who wants currentImage() after each imageShown(), counted (a broadcast of this view).
    // A renderer that presents on its own reads its frames back only while there is
    // someone: the copy from the GPU costs, and nobody else needs it (§11.10).
    void addImageReader();
    void removeImageReader();
    int imageReaders() const { return m_imageReaders; }

Q_SIGNALS:
    // The view transform changed: the panel's view, or Settings > Color Management. A
    // renderer that presents on its own (RTX) applies it again.
    void colorTransformChanged();
    // A new picture is shown: currentImage() has it.
    void imageShown();
    // imageReaders() changed: a renderer that presents on its own starts or stops reading back.
    void imageReadersChanged();

protected:
    // --- Hooks, for the subclass; all do nothing here --------------------------------

    // Why it can't render (no SDK, say), or nothing. Asked when the panel is made
    // and when Render is pressed; while there is one, Render does nothing.
    virtual std::optional<QString> setupProblem() { return std::nullopt; }
    // Render was checked or unchecked.
    virtual void startRender() {}
    virtual void stopRender() {}
    // Send the whole stage again: Refresh, another stage, or (by default) an edit.
    virtual void reload() {}
    // The camera moved, or another one was picked.
    virtual void cameraChanged(const RenderCamera& camera) { (void)camera; }
    // The image's size changed (the camera follows, as its aspect ratio did).
    virtual void sizeChanged(const QSize& size) { (void)size; }
    // The stage's time changed, coalesced while it plays (phase 5). Here: a camera prim is
    // sent again where it is now, and, while Update on Edits is on and something is
    // animated, the stage is sent again (reload()). A renderer that can move to a new
    // time in place does that instead.
    virtual void timeChanged(double time);
    // The stage was edited, editDelay() after the last edit, while Update on
    // Edits is on: every change since the last call. Calls reload() here; a
    // renderer that can update in place does that instead.
    virtual void stageEdited(const StageChanges& changes);
    // The panel is going away: end what it started. Called once, from the
    // subclass's destructor (closePanel()) or this one's.
    virtual void closing() {}
    // The renderer's own entries in the options menu (a render mode, Fit to View),
    // after the shared Camera, Resolution and Update on Edits, before Settings….
    virtual void populateRendererOptions(QMenu* menu) { (void)menu; }
    // The renderer's settings (§9), as final renderers list theirs: asked by finishSetup() and
    // again when Settings change, so a default may be read from Settings. None here.
    virtual std::vector<usdcc::render::RenderSettingField> settingsSchema() { return {}; }
    // Values changed (setSetting(), a reset, a session, a new default): all of them, and the keys
    // of those that changed. Here: reload(), when there is a stage. A renderer that can take a
    // value as it renders does that instead.
    virtual void settingsChanged(const SettingValues& values, const std::vector<PXR_NS::TfToken>& changed);
    // Save Image: PNG, JPEG or TIFF of the image shown; ".exr" writes the linear image
    // (showLinearImage()) without the view transform, and fails without one.
    virtual void saveRenderedImage(const QString& path);

    // Ends a subclass's constructor: the setup message, the camera list, the stage.
    void finishSetup();
    // Calls closing() once; a subclass calls it first in its destructor, while it
    // is still whole.
    void closePanel();

    void populateOptionsMenu(QMenu* menu) override;
    void onStageChanged(const StageRefPtr& stage) override;

private:
    void onRenderToggled(bool on);
    // Render's icon, text and tooltip: play, or stop while rendering.
    void showRenderButton(bool rendering);
    void onRefresh();
    void onStageObjectsChanged(const StageChanges& changes);
    void onViewportCameraChanged();
    void onEditTimeout();
    void onResized();
    void sendCamera();
    void sendSize();
    void fillCameras();
    void saveImage();
    void openSettings();
    void showProgress();
    void setStatus(const QString& text);
    void connectStage();
    QString idleMessage() const;
    // The linear image through the view transform, on a worker; one at a time.
    void transformLinearImage();
    // The options menu's Render Settings: a form of settingFields() (§9).
    void addSettingsMenu(QMenu* menu);
    // settingsChanged() for the keys whose value differs between `before` and now.
    void tellSettingsChanged(const SettingValues& before);
    const usdcc::render::RenderSettingField* settingField(const PXR_NS::TfToken& key) const;

    QToolButton* m_renderButton;
    QToolButton* m_refreshButton;
    QComboBox* m_cameraCombo;
    QComboBox* m_resolutionCombo;
    QHBoxLayout* m_extraToolbar;
    QCheckBox* m_liveCheck;
    QToolButton* m_saveButton;
    QToolButton* m_settingsButton;
    RenderImageView* m_view;
    QLabel* m_status;
    QTimer* m_editTimer;
    QTimer* m_cameraTimer;
    QTimer* m_sizeTimer;

    QString m_rendererName;
    QString m_settingsCategory;
    QString m_state;
    QElapsedTimer m_clock;  // since the last reload or camera change
    QSize m_size;           // the last size sent
    // The last camera sent, kept for when no viewport shows the stage.
    std::optional<RenderCamera> m_camera;
    std::optional<RenderCamera> m_localCamera;
    StageChanges m_pendingChanges;
    bool m_closed = false;
    bool m_setUp = false;
    QSize m_presentedSize;
    QImage m_readBack;  // A presented frame read back (showReadBackImage())
    int m_imageReaders = 0;
    std::string m_colorView;
    QImage m_linearImage;          // RGBA32FPx4
    bool m_transforming = false;   // a worker has the linear image
    bool m_transformAgain = false; // and a newer one, or another view, came meanwhile

    usdcc::core::Signal<const StageChanges&>::Connection m_stageChangedConnection;
    usdcc::core::Signal<>::Connection m_viewportConnection;
    usdcc::core::Signal<double>::Connection m_timeConnection;
    QTimer* m_timeTimer = nullptr;
    std::optional<bool> m_animated;  // stageIsAnimated(), until the next edit
    std::vector<usdcc::render::RenderSettingField> m_settingFields;
    SettingValues m_settingOverrides;
    UndoManager* m_undo = nullptr;
};

}  // namespace usdcc::usd
