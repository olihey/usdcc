#include "viewport_layers_dialog.h"

#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/hydra_viewport_window.h"
#include "usdcc/usd/render/render_pass.h"
#include "usdcc/usd/stage.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <QAbstractItemModel>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMetaObject>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

namespace usdcc::usd {

namespace {

constexpr int kIdRole = Qt::UserRole;

// Lists the stage's passes each time it opens: they come and go while the dialog is there.
class PassCombo : public QComboBox {
public:
    using QComboBox::QComboBox;
    std::function<void()> fill;

    void showPopup() override {
        if (fill) fill();
        QComboBox::showPopup();
    }
};

class LayersDialog : public QDialog {
public:
    explicit LayersDialog(ViewportViewPanel* panel) : QDialog(panel), m_panel(panel), m_viewport(panel->hydraWindow()) {
        setObjectName(QStringLiteral("viewportLayersDialog"));
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(tr("Layers - %1").arg(panel->windowTitle()));
        auto* layout = new QVBoxLayout(this);

        auto* listRow = new QHBoxLayout();
        m_list = new QListWidget(this);
        m_list->setObjectName(QStringLiteral("layersList"));
        m_list->setDragDropMode(QAbstractItemView::InternalMove);
        m_list->setToolTip(tr(
            "The layers over the viewport's renderer, the one on top first. Drag one to move it.\n"
            "The viewport's own renderer, the base, is always at the bottom."));
        listRow->addWidget(m_list, 1);
        auto* side = new QVBoxLayout();
        const auto addButton = [&](const QString& text, const char* name) {
            auto* button = new QPushButton(text, this);
            button->setObjectName(QString::fromLatin1(name));
            button->setAutoDefault(false);
            side->addWidget(button);
            return button;
        };
        auto* add = addButton(tr("Add"), "layersAdd");
        auto* renderers = new QMenu(add);
        add->setMenu(renderers);
        connect(renderers, &QMenu::aboutToShow, this, [this, renderers]() { fillAddMenu(renderers); });
        m_remove = addButton(tr("Remove"), "layersRemove");
        m_up = addButton(tr("Move Up"), "layersUp");
        m_down = addButton(tr("Move Down"), "layersDown");
        side->addStretch(1);
        listRow->addLayout(side);
        layout->addLayout(listRow, 1);

        auto* form = new QFormLayout();
        m_name = new QLineEdit(this);
        m_name->setObjectName(QStringLiteral("layerName"));
        m_renderer = new QComboBox(this);
        m_renderer->setObjectName(QStringLiteral("layerRenderer"));
        m_blend = new QComboBox(this);
        m_blend->setObjectName(QStringLiteral("layerBlend"));
        for (const LayerBlend blend : kLayerBlends) m_blend->addItem(tr(qPrintable(layerBlendLabel(blend))), static_cast<int>(blend));
        m_blend->setToolTip(tr("Over: all of its picture.\nDepth Tested: only where it isn't behind what is under it."));
        m_opacity = new QDoubleSpinBox(this);
        m_opacity->setObjectName(QStringLiteral("layerOpacity"));
        m_opacity->setRange(0.0, 100.0);
        m_opacity->setDecimals(0);
        m_opacity->setSingleStep(5.0);
        m_opacity->setSuffix(tr(" %"));
        m_scale = new QComboBox(this);
        m_scale->setObjectName(QStringLiteral("layerScale"));
        m_scale->addItem(tr("As the viewport"), 0);
        for (const int scale : kRenderScales) m_scale->addItem(tr("%1 %").arg(scale), scale);
        m_scale->setToolTip(tr("Of the viewport's resolution, or its size on screen: a lower one renders faster, and is scaled up"));
        m_shading = new QComboBox(this);
        m_shading->setObjectName(QStringLiteral("layerShading"));
        for (const ShadingMode shading : kShadingModes) {
            m_shading->addItem(tr(qPrintable(shadingModeLabel(shading))), static_cast<int>(shading));
        }
        m_shading->setToolTip(tr("Storm draws the shading modes. Every other renderer draws Smooth Shaded."));
        m_pass = new PassCombo(this);
        m_pass->setObjectName(QStringLiteral("layerPass"));
        m_pass->setToolTip(tr("The RenderPass prim it's drawn as"));
        m_pass->fill = [this]() { fillPasses(); };
        m_wait = new QCheckBox(tr("Wait for its picture"), this);
        m_wait->setObjectName(QStringLiteral("layerWait"));
        m_wait->setToolTip(
            tr("Shows a frame only once this renderer has drawn it too, so that it isn't behind the others while something "
               "moves.\nThe viewport is then as slow as this renderer. It waits for 5 seconds a frame at most, or for half a second "
               "if the renderer shows its picture while it refines."));
        m_settings = new QPushButton(tr("Settings in Viewport Renderer"), this);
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

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
        buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

        connect(m_list, &QListWidget::currentItemChanged, this, [this]() { showPicked(); });
        connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
            const bool on = item->checkState() == Qt::Checked;
            if (isBase(item)) {
                m_viewport->setBaseShown(on);
                return;
            }
            m_viewport->editLayer(idOf(item), [on](ViewportLayer& layer) { layer.enabled = on; });
        });
        // Once the drop is over: the list is filled again by what this changes.
        connect(m_list->model(), &QAbstractItemModel::rowsMoved, this,
                [this]() { QMetaObject::invokeMethod(this, [this]() { takeOrder(); }, Qt::QueuedConnection); });
        connect(m_remove, &QPushButton::clicked, this, [this]() { m_viewport->removeLayer(picked()); });
        connect(m_up, &QPushButton::clicked, this, [this]() { move(1); });
        connect(m_down, &QPushButton::clicked, this, [this]() { move(-1); });
        connect(m_name, &QLineEdit::textEdited, this, [this](const QString& text) {
            m_viewport->editLayer(picked(), [&text](ViewportLayer& layer) { layer.name = text.trimmed().toStdString(); });
        });
        // The user's choices only, not those showPicked() makes.
        connect(m_renderer, &QComboBox::activated, this, [this]() {
            m_viewport->setLayerRenderer(picked(), PXR_NS::TfToken(m_renderer->currentData().toString().toStdString()));
        });
        connect(m_shading, &QComboBox::activated, this, [this]() {
            const auto shading = static_cast<ShadingMode>(m_shading->currentData().toInt());
            m_viewport->editLayer(picked(), [shading](ViewportLayer& layer) { layer.shading = shading; });
        });
        connect(m_pass, &QComboBox::activated, this, [this]() {
            const std::string path = m_pass->currentData().toString().toStdString();
            m_viewport->editLayer(picked(), [&path](ViewportLayer& layer) {
                layer.renderPass = path.empty() ? PXR_NS::SdfPath() : PXR_NS::SdfPath(path);
            });
        });
        connect(m_blend, &QComboBox::activated, this, [this]() {
            const auto blend = static_cast<LayerBlend>(m_blend->currentData().toInt());
            m_viewport->editLayer(picked(), [blend](ViewportLayer& layer) { layer.blend = blend; });
        });
        connect(m_opacity, &QDoubleSpinBox::valueChanged, this, [this](double percent) {
            m_viewport->editLayer(picked(), [percent](ViewportLayer& layer) { layer.opacity = percent / 100.0; });
        });
        connect(m_scale, &QComboBox::activated, this, [this]() {
            const int scale = m_scale->currentData().toInt();
            m_viewport->editLayer(picked(), [scale](ViewportLayer& layer) {
                layer.renderScale = scale ? std::optional<int>(scale) : std::nullopt;
            });
        });
        connect(m_wait, &QCheckBox::clicked, this, [this](bool on) {
            m_viewport->editLayer(picked(), [on](ViewportLayer& layer) { layer.waitForPicture = on; });
        });
        connect(m_settings, &QPushButton::clicked, this, [this]() {
            m_panel->showRendererSettings(picked());  // empty with the base picked: its own
        });

        // The names of the renderers are there once the viewport has drawn.
        connect(m_viewport, &HydraViewportWindow::rendererPluginsChanged, this, [this]() { refresh(); });
        connect(m_viewport, &HydraViewportWindow::rendererChanged, this, [this]() { refresh(); });
        connect(m_viewport, &HydraViewportWindow::layersChanged, this, [this]() { refresh(); });
        refresh();
    }

private:
    static std::string idOf(const QListWidgetItem* item) {
        return item ? item->data(kIdRole).toString().toStdString() : std::string();
    }
    // The picked layer's id, empty with the base picked.
    std::string picked() const { return idOf(m_list->currentItem()); }
    // The viewport's own renderer has the last row, without an id.
    static bool isBase(const QListWidgetItem* item) { return item && idOf(item).empty(); }

    QString baseTitle() const {
        const PXR_NS::TfToken renderer = m_viewport->currentRendererPlugin();
        const QString name = m_viewport->rendererDisplayName(renderer);
        if (!name.isEmpty()) return tr("%1 (base)").arg(name);
        return renderer.IsEmpty() ? tr("Base") : tr("%1 (base)").arg(QString::fromStdString(renderer.GetString()));
    }

    void fillAddMenu(QMenu* menu) {
        menu->clear();
        for (const PXR_NS::TfToken& renderer : m_viewport->rendererPlugins()) {
            QString name = m_viewport->rendererDisplayName(renderer);
            QAction* action = menu->addAction(name.replace(QLatin1Char('&'), QStringLiteral("&&")));
            connect(action, &QAction::triggered, this, [this, renderer]() { pick(m_viewport->addLayer(renderer)); });
        }
        if (menu->isEmpty()) menu->addAction(tr("The viewport has no renderers until it has drawn"))->setEnabled(false);
    }

    void pick(const std::string& id) {
        for (int row = 0; row < m_list->count(); ++row) {
            if (idOf(m_list->item(row)) == id) m_list->setCurrentRow(row);
        }
    }

    // `up` places towards the top.
    void move(int up) {
        const std::vector<ViewportLayer>& layers = m_viewport->layers();
        const std::string id = picked();
        const auto found = std::find_if(layers.begin(), layers.end(), [&](const ViewportLayer& layer) { return layer.id == id; });
        if (found != layers.end()) m_viewport->moveLayer(id, static_cast<int>(found - layers.begin()) + up);
    }

    // The layers in the list's order, after a drag in it.
    void takeOrder() {
        std::vector<ViewportLayer> layers;
        for (int row = m_list->count() - 1; row >= 0; --row) {
            if (const ViewportLayer* layer = m_viewport->layer(idOf(m_list->item(row)))) layers.push_back(*layer);
        }
        // One that came or went since: the next refresh() has the list right again.
        if (layers.size() == m_viewport->layers().size()) m_viewport->setLayers(layers);
        refresh();  // also when the order is as it was: one may have been dropped under the base
    }

    void refresh() {
        const std::vector<ViewportLayer>& layers = m_viewport->layers();
        {
            const QSignalBlocker block(m_list);
            const std::string kept = picked();
            const bool keptBase = isBase(m_list->currentItem());
            const int row = std::max(0, m_list->currentRow());
            const int count = static_cast<int>(layers.size());
            while (m_list->count() > count + 1) delete m_list->takeItem(m_list->count() - 1);
            while (m_list->count() < count + 1) m_list->addItem(QString());
            QListWidgetItem* base = m_list->item(count);
            base->setData(kIdRole, QString());
            base->setText(baseTitle());
            // Without layers it's always shown.
            base->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (count > 0 ? Qt::ItemIsUserCheckable : Qt::NoItemFlags));
            base->setCheckState(m_viewport->isBaseShown() ? Qt::Checked : Qt::Unchecked);
            int current = keptBase ? count : std::min(row, std::max(0, count - 1));
            for (int i = 0; i < count; ++i) {
                const ViewportLayer& layer = layers[layers.size() - 1 - static_cast<std::size_t>(i)];
                QListWidgetItem* item = m_list->item(i);
                item->setData(kIdRole, QString::fromStdString(layer.id));
                item->setText(m_viewport->layerTitle(layer));
                // Dropped between two others, never onto one, which would replace it.
                item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
                item->setCheckState(layer.enabled ? Qt::Checked : Qt::Unchecked);
                if (layer.id == kept) current = i;
            }
            m_list->setCurrentRow(current);
        }
        showPicked();
    }

    void fillPasses() {
        const ViewportLayer* layer = m_viewport->layer(picked());
        const QSignalBlocker block(m_pass);
        m_pass->clear();
        m_pass->addItem(tr("None: the full scene"), QString());
        if (const StageRefPtr stage = m_panel->currentStage()) {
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

    // The picked layer in the fields.
    void showPicked() {
        const ViewportLayer* layer = m_viewport->layer(picked());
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
        m_name->setPlaceholderText(m_viewport->layerTitle(unnamed));
        for (const PXR_NS::TfToken& renderer : m_viewport->rendererPlugins()) {
            m_renderer->addItem(m_viewport->rendererDisplayName(renderer), QString::fromStdString(renderer.GetString()));
        }
        const QString renderer = QString::fromStdString(layer->renderer.GetString());
        if (m_renderer->findData(renderer) < 0) m_renderer->addItem(m_viewport->layerTitle(unnamed), renderer);
        m_renderer->setCurrentIndex(m_renderer->findData(renderer));
        const bool drawsShading = HydraViewportWindow::rendererDrawsShadingModes(layer->renderer);
        m_shading->setEnabled(drawsShading);
        m_shading->setCurrentIndex(m_shading->findData(static_cast<int>(drawsShading ? layer->shading : ShadingMode::SmoothShaded)));
        m_blend->setCurrentIndex(m_blend->findData(static_cast<int>(layer->blend)));
        m_opacity->setValue(layer->opacity * 100.0);
        m_scale->setCurrentIndex(m_scale->findData(layer->renderScale.value_or(0)));
        m_wait->setChecked(layer->waitForPicture);
    }

    ViewportViewPanel* m_panel;
    HydraViewportWindow* m_viewport;
    QListWidget* m_list = nullptr;
    QPushButton* m_remove = nullptr;
    QPushButton* m_up = nullptr;
    QPushButton* m_down = nullptr;
    QLineEdit* m_name = nullptr;
    QComboBox* m_renderer = nullptr;
    QComboBox* m_shading = nullptr;
    PassCombo* m_pass = nullptr;
    QComboBox* m_blend = nullptr;
    QDoubleSpinBox* m_opacity = nullptr;
    QComboBox* m_scale = nullptr;
    QCheckBox* m_wait = nullptr;
    QPushButton* m_settings = nullptr;
};

}  // namespace

QDialog* makeViewportLayersDialog(ViewportViewPanel* panel) { return new LayersDialog(panel); }

}  // namespace usdcc::usd
