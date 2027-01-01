#include "usdcc/usd/viewport_layers_view_panel.h"

#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/render/render_pass.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QAbstractItemModel>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMetaObject>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

namespace {

constexpr int kIdRole = Qt::UserRole;

// Lists the stage's passes each time it opens: they come and go while the panel is there.
class PassCombo : public QComboBox {
public:
    using QComboBox::QComboBox;
    std::function<void()> fill;

    void showPopup() override {
        if (fill) fill();
        QComboBox::showPopup();
    }
};

std::function<ViewportLayersViewPanel*(const StageRefPtr&)>& openHook() {
    static std::function<ViewportLayersViewPanel*(const StageRefPtr&)> hook;
    return hook;
}

std::string idOf(const QListWidgetItem* item) { return item ? item->data(kIdRole).toString().toStdString() : std::string(); }

// The viewport's own renderer has the last row, without an id.
bool isBase(const QListWidgetItem* item) { return item && idOf(item).empty(); }

QString baseTitle(const HydraViewportWindow& window) {
    const PXR_NS::TfToken renderer = window.currentRendererPlugin();
    const QString name = window.rendererDisplayName(renderer);
    if (!name.isEmpty()) return ViewportLayersViewPanel::tr("%1 (base)").arg(name);
    return renderer.IsEmpty() ? ViewportLayersViewPanel::tr("Base") : ViewportLayersViewPanel::tr("%1 (base)").arg(QString::fromStdString(renderer.GetString()));
}
}  // namespace

ViewportLayersViewPanel::ViewportLayersViewPanel(StageManager* stageManager, StageRefPtr stage, const QString& title,
                                                 QWidget* parent)
    : ViewportTargetViewPanel(stageManager, std::move(stage), title, Offers::Viewports, parent) {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(container);
    toolbar->setObjectName(QStringLiteral("panelToolbar"));  // styled by theme/app.qss
    toolbar->setAttribute(Qt::WA_StyledBackground);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    addPanelControls(toolbarLayout);
    addShowing(toolbarLayout, QStringLiteral("viewportLayersShowing"),
               tr("Whose layers are shown: the viewport used last, or one that is picked here"));
    layout->addWidget(toolbar);

    auto* scroll = new QScrollArea(container);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget(scroll);
    auto* column = new QVBoxLayout(page);
    m_note = new QLabel(page);
    m_note->setObjectName(QStringLiteral("viewportLayersNote"));
    m_note->setWordWrap(true);
    m_note->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    column->addWidget(m_note);
    m_editor = makeEditor(page);
    column->addWidget(m_editor, 1);
    scroll->setWidget(page);
    layout->addWidget(scroll, 1);
    setContentWidget(container);

    connectEditor();
    start();
}

QWidget* ViewportLayersViewPanel::makeEditor(QWidget* parent) {
    auto* editor = new QWidget(parent);
    auto* layout = new QVBoxLayout(editor);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* listRow = new QHBoxLayout();
    m_list = new QListWidget(editor);
    m_list->setObjectName(QStringLiteral("layersList"));
    m_list->setDragDropMode(QAbstractItemView::InternalMove);
    m_list->setToolTip(tr(
        "The layers over the viewport's renderer, the one on top first. Drag one to move it.\n"
        "The viewport's own renderer, the base, is always at the bottom."));
    listRow->addWidget(m_list, 1);
    auto* side = new QVBoxLayout();
    const auto addButton = [&](const QString& text, const char* name) {
        auto* button = new QPushButton(text, editor);
        button->setObjectName(QString::fromLatin1(name));
        button->setAutoDefault(false);
        side->addWidget(button);
        return button;
    };
    m_add = addButton(tr("Add"), "layersAdd");
    auto* renderers = new QMenu(m_add);
    m_add->setMenu(renderers);
    connect(renderers, &QMenu::aboutToShow, this, [this, renderers]() { fillAddMenu(renderers); });
    m_remove = addButton(tr("Remove"), "layersRemove");
    m_up = addButton(tr("Move Up"), "layersUp");
    m_down = addButton(tr("Move Down"), "layersDown");
    side->addStretch(1);
    listRow->addLayout(side);
    layout->addLayout(listRow, 1);

    auto* form = new QFormLayout();
    m_name = new QLineEdit(editor);
    m_name->setObjectName(QStringLiteral("layerName"));
    m_renderer = new QComboBox(editor);
    m_renderer->setObjectName(QStringLiteral("layerRenderer"));
    m_blend = new QComboBox(editor);
    m_blend->setObjectName(QStringLiteral("layerBlend"));
    for (const LayerBlend blend : kLayerBlends) m_blend->addItem(tr(qPrintable(layerBlendLabel(blend))), static_cast<int>(blend));
    m_blend->setToolTip(tr("Over: all of its picture.\nDepth Tested: only where it isn't behind what is under it."));
    m_opacity = new QDoubleSpinBox(editor);
    m_opacity->setObjectName(QStringLiteral("layerOpacity"));
    m_opacity->setRange(0.0, 100.0);
    m_opacity->setDecimals(0);
    m_opacity->setSingleStep(5.0);
    m_opacity->setSuffix(tr(" %"));
    m_scale = new QComboBox(editor);
    m_scale->setObjectName(QStringLiteral("layerScale"));
    m_scale->addItem(tr("As the viewport"), 0);
    for (const int scale : kRenderScales) m_scale->addItem(tr("%1 %").arg(scale), scale);
    m_scale->setToolTip(tr("Of the viewport's resolution, or its size on screen: a lower one renders faster, and is scaled up"));
    m_shading = new QComboBox(editor);
    m_shading->setObjectName(QStringLiteral("layerShading"));
    for (const ShadingMode shading : kShadingModes) {
        m_shading->addItem(tr(qPrintable(shadingModeLabel(shading))), static_cast<int>(shading));
    }
    m_shading->setToolTip(tr("Storm draws the shading modes. Every other renderer draws Smooth Shaded."));
    auto* pass = new PassCombo(editor);
    m_pass = pass;
    m_pass->setObjectName(QStringLiteral("layerPass"));
    m_pass->setToolTip(tr("The RenderPass prim it's drawn as"));
    pass->fill = [this]() { fillPasses(); };
    m_wait = new QCheckBox(tr("Wait for its picture"), editor);
    m_wait->setObjectName(QStringLiteral("layerWait"));
    m_wait->setToolTip(
        tr("Shows a frame only once this renderer has drawn it too, so that it isn't behind the others while something "
           "moves.\nThe viewport is then as slow as this renderer. It waits for 5 seconds a frame at most, or for half a second "
           "if the renderer shows its picture while it refines."));
    m_settings = new QPushButton(tr("Settings in Viewport Renderer"), editor);
    m_settings->setObjectName(QStringLiteral("layerSettings"));
    m_settings->setAutoDefault(false);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Renderer:"), m_renderer);
    form->addRow(tr("Shading:"), m_shading);
    form->addRow(tr("Render Pass:"), m_pass);
    form->addRow(tr("Blend:"), m_blend);
    form->addRow(tr("Opacity:"), m_opacity);
    form->addRow(tr("Render Scale:"), m_scale);
    form->addRow(QString(), m_wait);
    form->addRow(QString(), m_settings);
    layout->addLayout(form);
    return editor;
}

void ViewportLayersViewPanel::connectEditor() {
    connect(m_list, &QListWidget::currentItemChanged, this, [this]() { showPicked(); });
    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        HydraViewportWindow* window = shownWindow();
        if (!window) return;
        const bool on = item->checkState() == Qt::Checked;
        if (isBase(item)) {
            window->setBaseShown(on);
            return;
        }
        window->editLayer(idOf(item), [on](ViewportLayer& layer) { layer.enabled = on; });
    });
    // Once the drop is over: the list is filled again by what this changes.
    connect(m_list->model(), &QAbstractItemModel::rowsMoved, this,
            [this]() { QMetaObject::invokeMethod(this, [this]() { takeOrder(); }, Qt::QueuedConnection); });
    connect(m_remove, &QPushButton::clicked, this, [this]() {
        if (HydraViewportWindow* window = shownWindow()) window->removeLayer(picked());
    });
    connect(m_up, &QPushButton::clicked, this, [this]() { move(1); });
    connect(m_down, &QPushButton::clicked, this, [this]() { move(-1); });
    connect(m_name, &QLineEdit::textEdited, this, [this](const QString& text) {
        editPicked([&text](ViewportLayer& layer) { layer.name = text.trimmed().toStdString(); });
    });
    // The user's choices only, not those showPicked() makes.
    connect(m_renderer, &QComboBox::activated, this, [this]() {
        HydraViewportWindow* window = shownWindow();
        if (window) window->setLayerRenderer(picked(), PXR_NS::TfToken(m_renderer->currentData().toString().toStdString()));
    });
    connect(m_shading, &QComboBox::activated, this, [this]() {
        const auto shading = static_cast<ShadingMode>(m_shading->currentData().toInt());
        editPicked([shading](ViewportLayer& layer) { layer.shading = shading; });
    });
    connect(m_pass, &QComboBox::activated, this, [this]() {
        const std::string path = m_pass->currentData().toString().toStdString();
        editPicked([&path](ViewportLayer& layer) {
            layer.renderPass = path.empty() ? PXR_NS::SdfPath() : PXR_NS::SdfPath(path);
        });
    });
    connect(m_blend, &QComboBox::activated, this, [this]() {
        const auto blend = static_cast<LayerBlend>(m_blend->currentData().toInt());
        editPicked([blend](ViewportLayer& layer) { layer.blend = blend; });
    });
    connect(m_opacity, &QDoubleSpinBox::valueChanged, this, [this](double percent) {
        editPicked([percent](ViewportLayer& layer) { layer.opacity = percent / 100.0; });
    });
    connect(m_scale, &QComboBox::activated, this, [this]() {
        const int scale = m_scale->currentData().toInt();
        editPicked([scale](ViewportLayer& layer) {
            layer.renderScale = scale ? std::optional<int>(scale) : std::nullopt;
        });
    });
    connect(m_wait, &QCheckBox::clicked, this, [this](bool on) {
        editPicked([on](ViewportLayer& layer) { layer.waitForPicture = on; });
    });
    connect(m_settings, &QPushButton::clicked, this, [this]() {
        // Without an id, with the base picked: the viewport's own.
        if (ViewportViewPanel* viewport = shownViewport()) viewport->showRendererSettings(picked());
    });
}

usdcc::ui::ViewPanel* ViewportLayersViewPanel::duplicate(QWidget* parent) const {
    auto* copy = new ViewportLayersViewPanel(stageManager(), currentStage(), windowTitle(), parent);
    copy->takeTargetOf(*this);
    return copy;
}

void ViewportLayersViewPanel::populateOptionsMenu(QMenu* menu) {
    QMenu* add = menu->addMenu(tr("Add Layer"));
    add->setObjectName(QStringLiteral("layersAddMenu"));
    add->setEnabled(shownWindow() != nullptr);
    fillAddMenu(add);
}

ViewportViewPanel* ViewportLayersViewPanel::shownViewport() const {
    return m_viewportId ? ViewportViewPanel::withId(m_viewportId) : nullptr;
}

HydraViewportWindow* ViewportLayersViewPanel::shownWindow() const {
    const ViewportViewPanel* viewport = shownViewport();
    return viewport ? viewport->hydraWindow() : nullptr;
}

std::string ViewportLayersViewPanel::picked() const { return idOf(m_list->currentItem()); }

void ViewportLayersViewPanel::editPicked(const std::function<void(ViewportLayer&)>& edit) {
    if (HydraViewportWindow* window = shownWindow()) window->editLayer(picked(), edit);
}

void ViewportLayersViewPanel::fillAddMenu(QMenu* menu) {
    menu->clear();
    const HydraViewportWindow* window = shownWindow();
    if (!window) return;
    for (const PXR_NS::TfToken& renderer : window->rendererPlugins()) {
        QString name = window->rendererDisplayName(renderer);
        QAction* action = menu->addAction(name.replace(QLatin1Char('&'), QStringLiteral("&&")));
        connect(action, &QAction::triggered, this, [this, renderer]() {
            if (HydraViewportWindow* shown = shownWindow()) pick(shown->addLayer(renderer));
        });
    }
    if (menu->isEmpty()) menu->addAction(tr("The viewport has no renderers until it has drawn"))->setEnabled(false);
}

void ViewportLayersViewPanel::pick(const std::string& id) {
    for (int row = 0; row < m_list->count(); ++row) {
        if (idOf(m_list->item(row)) == id) m_list->setCurrentRow(row);
    }
}

void ViewportLayersViewPanel::move(int up) {
    HydraViewportWindow* window = shownWindow();
    if (!window) return;
    const std::vector<ViewportLayer>& layers = window->layers();
    const std::string id = picked();
    const auto found = std::find_if(layers.begin(), layers.end(), [&](const ViewportLayer& layer) { return layer.id == id; });
    if (found != layers.end()) window->moveLayer(id, static_cast<int>(found - layers.begin()) + up);
}

void ViewportLayersViewPanel::takeOrder() {
    HydraViewportWindow* window = shownWindow();
    if (!window) return;
    std::vector<ViewportLayer> layers;
    for (int row = m_list->count() - 1; row >= 0; --row) {
        if (const ViewportLayer* layer = window->layer(idOf(m_list->item(row)))) layers.push_back(*layer);
    }
    // One that came or went since: the next refresh() has the list right again.
    if (layers.size() == window->layers().size()) window->setLayers(layers);
    refresh();  // also when the order is as it was: one may have been dropped under the base
}

void ViewportLayersViewPanel::showTarget(const Target& shown) {
    const bool sameViewport = shown.viewport == m_viewportId;
    m_viewportId = shown.viewport;
    const HydraViewportWindow* window = shownWindow();
    m_editor->setVisible(window != nullptr);
    m_note->setVisible(window == nullptr);
    if (!window) {
        m_note->setText(currentStage() ? tr("No open viewport shows this stage.") : tr("No open viewport to show. Pick a stage above."));
        return;
    }
    const std::vector<ViewportLayer>& layers = window->layers();
    {
        const QSignalBlocker block(m_list);
        // Another viewport's layers may have the same ids.
        const std::string kept = sameViewport ? picked() : std::string();
        const bool keptBase = sameViewport && isBase(m_list->currentItem());
        const int row = sameViewport ? std::max(0, m_list->currentRow()) : 0;
        const int count = static_cast<int>(layers.size());
        while (m_list->count() > count + 1) delete m_list->takeItem(m_list->count() - 1);
        while (m_list->count() < count + 1) m_list->addItem(QString());
        QListWidgetItem* base = m_list->item(count);
        base->setData(kIdRole, QString());
        base->setText(baseTitle(*window));
        // Without layers it's always shown.
        base->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (count > 0 ? Qt::ItemIsUserCheckable : Qt::NoItemFlags));
        base->setCheckState(window->isBaseShown() ? Qt::Checked : Qt::Unchecked);
        int current = keptBase ? count : std::min(row, std::max(0, count - 1));
        for (int i = 0; i < count; ++i) {
            const ViewportLayer& layer = layers[layers.size() - 1 - static_cast<std::size_t>(i)];
            QListWidgetItem* item = m_list->item(i);
            item->setData(kIdRole, QString::fromStdString(layer.id));
            item->setText(window->layerTitle(layer));
            // Dropped between two others, never onto one, which would replace it.
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
            item->setCheckState(layer.enabled ? Qt::Checked : Qt::Unchecked);
            if (layer.id == kept) current = i;
        }
        m_list->setCurrentRow(current);
    }
    showPicked();
}

void ViewportLayersViewPanel::fillPasses() {
    const ViewportViewPanel* viewport = shownViewport();
    if (!viewport) return;
    const ViewportLayer* layer = viewport->hydraWindow()->layer(picked());
    const QSignalBlocker block(m_pass);
    m_pass->clear();
    m_pass->addItem(tr("None: the full scene"), QString());
    if (const StageRefPtr stage = viewport->currentStage()) {
        for (const PXR_NS::SdfPath& path : usdcc::render::renderPassPrims(stage->usdStage())) {
            m_pass->addItem(QString::fromStdString(path.GetName()), QString::fromStdString(path.GetString()));
            m_pass->setItemData(m_pass->count() - 1, QString::fromStdString(path.GetString()), Qt::ToolTipRole);
        }
    }
    const QString wanted = layer ? QString::fromStdString(layer->renderPass.GetString()) : QString();
    // One the stage hasn't any more: the full scene is drawn until it has it again.
    if (m_pass->findData(wanted) < 0) m_pass->addItem(tr("%1 (missing)").arg(wanted), wanted);
    m_pass->setCurrentIndex(m_pass->findData(wanted));
}

void ViewportLayersViewPanel::showPicked() {
    const HydraViewportWindow* window = shownWindow();
    if (!window) return;
    const ViewportLayer* layer = window->layer(picked());
    for (QWidget* widget : std::initializer_list<QWidget*>{m_remove, m_name, m_renderer, m_shading, m_pass, m_blend, m_opacity, m_scale, m_wait, m_settings}) {
        widget->setEnabled(layer != nullptr);
    }
    const int row = m_list->currentRow();
    m_up->setEnabled(layer && row > 0);
    m_down->setEnabled(layer && row + 2 < m_list->count());  // the base stays below
    if (isBase(m_list->currentItem())) m_settings->setEnabled(true);
    fillPasses();
    const QSignalBlocker blockName(m_name), blockOpacity(m_opacity);
    m_renderer->clear();
    if (!layer) {
        m_name->clear();
        m_name->setPlaceholderText(QString());
        m_wait->setChecked(false);
        return;
    }
    // Not while it's typed in, where a space at the end isn't the name's yet.
    if (m_name->text().trimmed().toStdString() != layer->name) m_name->setText(QString::fromStdString(layer->name));
    ViewportLayer unnamed = *layer;
    unnamed.name.clear();
    m_name->setPlaceholderText(window->layerTitle(unnamed));
    for (const PXR_NS::TfToken& renderer : window->rendererPlugins()) {
        m_renderer->addItem(window->rendererDisplayName(renderer), QString::fromStdString(renderer.GetString()));
    }
    const QString renderer = QString::fromStdString(layer->renderer.GetString());
    if (m_renderer->findData(renderer) < 0) m_renderer->addItem(window->layerTitle(unnamed), renderer);
    m_renderer->setCurrentIndex(m_renderer->findData(renderer));
    const bool drawsShading = HydraViewportWindow::rendererDrawsShadingModes(layer->renderer);
    m_shading->setEnabled(drawsShading);
    m_shading->setCurrentIndex(m_shading->findData(static_cast<int>(drawsShading ? layer->shading : ShadingMode::SmoothShaded)));
    m_blend->setCurrentIndex(m_blend->findData(static_cast<int>(layer->blend)));
    m_opacity->setValue(layer->opacity * 100.0);
    m_scale->setCurrentIndex(m_scale->findData(layer->renderScale.value_or(0)));
    m_wait->setChecked(layer->waitForPicture);
}

void ViewportLayersViewPanel::setOpenHook(std::function<ViewportLayersViewPanel*(const StageRefPtr&)> open) {
    openHook() = std::move(open);
}

ViewportLayersViewPanel* ViewportLayersViewPanel::showFor(ViewportViewPanel* viewport) {
    if (!viewport) return nullptr;
    return qobject_cast<ViewportLayersViewPanel*>(bringForward(staticMetaObject, {viewport->id(), {}}, openHook()));
}

}  // namespace usdcc::usd
