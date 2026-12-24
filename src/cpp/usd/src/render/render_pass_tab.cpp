#include "usdcc/usd/render/render_pass_tab.h"

#include "usdcc/ui/category_section.h"
#include "usdcc/ui/theme.h"
#include "usdcc/usd/prim_icons.h"
#include "usdcc/usd/prim_path_list.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/viewport_view_panel.h"

#include <pxr/usd/usd/prim.h>

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::render {

namespace {

// Counting stops here: past it a number says nothing more.
constexpr std::size_t kCountLimit = 10000;
// An expression with more members than this isn't turned into a list.
constexpr std::size_t kListLimit = 1000;

QString text(const std::string& s) { return QString::fromStdString(s); }

QString primCount(std::size_t count) {
    return count == 1 ? RenderPassTab::tr("1 prim") : RenderPassTab::tr("%1 prims").arg(count);
}

}  // namespace

RenderPassTab::RenderPassTab(usdcc::usd::StageManager* stageManager, Edit edit, QWidget* parent)
    : QWidget(parent), m_stageManager(stageManager), m_edit(std::move(edit)), m_rows(4) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* page = new QWidget(scroll);
    auto* layout = new QVBoxLayout(page);
    scroll->setWidget(page);

    m_objects = new QButtonGroup(this);
    auto* choices = new QHBoxLayout();
    choices->addWidget(new QLabel(tr("Objects"), page));
    const auto choice = [&](PassObjects objects, const QString& label, const QString& name, const QString& tip) {
        auto* button = new QRadioButton(label, page);
        button->setObjectName(name);
        button->setToolTip(tip);
        m_objects->addButton(button, static_cast<int>(objects));
        choices->addWidget(button);
    };
    choice(PassObjects::Everything, tr("Everything"), QStringLiteral("passEverything"), tr("Render every object of the stage"));
    choice(PassObjects::Except, tr("Everything Except"), QStringLiteral("passExcept"), tr("Render every object but those listed"));
    choice(PassObjects::Only, tr("Only These"), QStringLiteral("passOnly"),
           tr("Render the objects listed and nothing else. Lights are objects too: list those it needs"));
    choices->addStretch(1);
    layout->addLayout(choices);
    connect(m_objects, &QButtonGroup::idClicked, this, [this](int id) { setObjects(static_cast<PassObjects>(id)); });

    makeList(PassList::Objects, QString(), page);
    m_addLights = new QPushButton(tr("Add All Lights"), page);
    m_addLights->setObjectName(QStringLiteral("passAddLights"));
    m_addLights->setToolTip(tr("List the stage's lights that aren't in the pass. One made later isn't in it until it's added"));
    connect(m_addLights, &QPushButton::clicked, this, &RenderPassTab::addAllLights);
    row(PassList::Objects).list->addButton(m_addLights);
    makeList(PassList::Removed, tr("Remove from Scene"), page);
    makeList(PassList::HiddenFromCamera, tr("Hidden from Camera"), page);
    makeList(PassList::Holdout, tr("Holdout"), page);
    row(PassList::Removed).section->setToolTip(tr("As if they weren't in the stage: no shadows, no reflections"));
    row(PassList::HiddenFromCamera).section->setToolTip(tr("Not seen by the camera, but casting shadows and showing in reflections"));
    row(PassList::Holdout).section->setToolTip(tr("Cut out of the image, for compositing"));
    layout->addStretch(1);

    m_showInViewport = new QPushButton(tr("Show in Viewport"), this);
    m_showInViewport->setObjectName(QStringLiteral("passShowInViewport"));
    m_showInViewport->setCheckable(true);
    m_showInViewport->setToolTip(tr("Draw this pass in the active viewport, or the full scene again"));
    auto* bottom = new QHBoxLayout();
    bottom->addStretch(1);
    bottom->addWidget(m_showInViewport);
    outer->addLayout(bottom);
    connect(m_showInViewport, &QPushButton::clicked, this, [this](bool on) {
        if (auto* viewport = usdcc::usd::ViewportViewPanel::viewportFor(m_stage)) viewport->setRenderPass(on ? m_pass : SdfPath());
        refreshShown();
    });
    m_viewportsConnection = usdcc::usd::ViewportViewPanel::viewportsChanged().connect([this]() { refreshShown(); });
    refreshShown();
}

void RenderPassTab::refreshShown() {
    const usdcc::usd::ViewportViewPanel* viewport = usdcc::usd::ViewportViewPanel::viewportFor(m_stage);
    m_showInViewport->setEnabled(viewport != nullptr);
    m_showInViewport->setChecked(viewport && !m_pass.IsEmpty() && viewport->renderPass() == m_pass);
}

void RenderPassTab::makeList(PassList which, const QString& title, QWidget* parent) {
    static const char* const names[] = {"Objects", "Removed", "HiddenFromCamera", "Holdout"};
    const QString name = QString::fromLatin1(names[static_cast<int>(which)]);
    ListRow& r = m_rows[static_cast<std::size_t>(which)];
    r.which = which;
    r.title = title;
    r.list = new usdcc::usd::PrimPathList(parent);
    r.list->setObjectName(QStringLiteral("pass") + name);
    r.add = new QPushButton(tr("Add Selected"), r.list);
    r.add->setObjectName(QStringLiteral("passAdd") + name);
    r.add->setToolTip(tr("List the prims selected in the stage"));
    r.list->addButton(r.add);
    if (which != PassList::HiddenFromCamera) {
        r.expression = new QPushButton(tr("Expression…"), r.list);
        r.expression->setObjectName(QStringLiteral("passExpression") + name);
        r.expression->setToolTip(tr("Choose by a path expression in place of a list: /World/Characters//"));
        r.list->addButton(r.expression);
        connect(r.expression, &QPushButton::clicked, this, [this, which]() { editExpression(which); });
    }
    r.toList = new QPushButton(tr("Make a List"), r.list);
    r.toList->setObjectName(QStringLiteral("passToList") + name);
    r.toList->setToolTip(tr("List the prims this chooses now, in place of the expression"));
    r.list->addButton(r.toList);
    auto* select = new QPushButton(tr("Select Members"), r.list);
    select->setObjectName(QStringLiteral("passSelect") + name);
    select->setToolTip(tr("Select the prims this chooses, the topmost of each branch"));
    r.list->addButton(select);
    r.note = new QLabel(parent);
    r.note->setObjectName(QStringLiteral("passNote") + name);
    r.note->setWordWrap(true);
    r.note->hide();
    const auto recolor = [note = r.note]() {
        note->setStyleSheet(QStringLiteral("color: %1;").arg(usdcc::ui::theme::color(usdcc::ui::theme::Token::Warning).name()));
    };
    recolor();
    usdcc::ui::theme::onChanged(r.note, recolor);

    auto* layout = parent->layout();
    if (which == PassList::Objects) {
        layout->addWidget(r.list);
    } else {
        r.section = new usdcc::ui::CategorySection(QStringLiteral("pass") + name, title, parent);
        r.section->addRow(r.list);
        r.section->setCollapsed(true);
        layout->addWidget(r.section);
    }
    // Outside the section: also seen when it's folded.
    layout->addWidget(r.note);

    connect(r.add, &QPushButton::clicked, this, [this, which]() {
        if (m_stage) addPaths(which, m_stage->selectedPaths());
    });
    connect(r.toList, &QPushButton::clicked, this, [this, which]() {
        m_edit(tr("Make a List"), [this, which]() {
            const std::vector<SdfPath> members = passMembers(pass(), which, kListLimit + 1);
            // The members are what renders: a list of them is Only These.
            if (which == PassList::Objects && !setPassObjects(pass(), PassObjects::Only)) return false;
            return setPassPaths(pass(), which, members);
        });
        refresh();
    });
    connect(select, &QPushButton::clicked, this, [this, which]() { selectMembers(which); });
    connect(r.list, &usdcc::usd::PrimPathList::addRequested, this, [this, which](const std::vector<SdfPath>& paths) { addPaths(which, paths); });
    connect(r.list, &usdcc::usd::PrimPathList::removeRequested, this,
            [this, which](const std::vector<SdfPath>& paths) { removePaths(which, paths); });
}

UsdPrim RenderPassTab::pass() const { return m_stage && !m_pass.IsEmpty() ? m_stage->usdStage()->GetPrimAtPath(m_pass) : UsdPrim(); }

PassObjects RenderPassTab::shownObjects() const {
    const PassObjects objects = passObjects(pass());
    return objects == PassObjects::Everything && m_exceptNothing ? PassObjects::Except : objects;
}

void RenderPassTab::show(const usdcc::usd::StageRefPtr& stage, const SdfPath& pass, const SdfPath& camera) {
    if (stage != m_stage || pass != m_pass) m_exceptNothing = false;
    if (stage == m_stage && pass == m_pass && camera == m_camera && !m_stale) return;
    m_stage = stage;
    m_pass = pass;
    m_camera = camera;
    refresh();
}

void RenderPassTab::stageChanged(const usdcc::usd::StageChanges& changes) {
    if (!changes.resyncedPaths.empty() || changes.affectsPrim(m_pass)) m_stale = true;
}

void RenderPassTab::refresh() {
    m_stale = false;
    refreshShown();
    if (!pass()) return;
    const PassObjects objects = shownObjects();
    {
        const QSignalBlocker block(m_objects);
        if (QAbstractButton* button = m_objects->button(static_cast<int>(objects))) button->setChecked(true);
    }
    for (const ListRow& r : m_rows) refreshList(r);
    // Everything has nothing to list, unless the prim has something the choices don't show.
    const ListRow& list = row(PassList::Objects);
    list.list->setVisible(objects != PassObjects::Everything || !list.list->isList());
    m_addLights->setVisible(objects == PassObjects::Only && list.list->isList());
    if (list.expression) list.expression->setVisible(objects == PassObjects::Only);
}

void RenderPassTab::refreshList(const ListRow& r) {
    const PassListState state = passList(pass(), r.which);
    const UsdStageRefPtr stage = m_stage->usdStage();
    std::vector<usdcc::usd::PrimPathList::Row> rows;
    for (const SdfPath& path : state.paths) {
        usdcc::usd::PrimPathList::Row shown;
        shown.path = path;
        if (const UsdPrim prim = stage->GetPrimAtPath(path)) {
            shown.icon = usdcc::usd::prim_icons::icon(prim);
            const std::size_t count = countPrims(stage, path, kCountLimit);
            shown.detail = count >= kCountLimit ? tr("%1 prims or more").arg(kCountLimit) : primCount(count);
            if (prim.IsInstanceProxy()) shown.problem = tr("inside an instance");
        } else {
            shown.problem = tr("not in the stage");
        }
        rows.push_back(std::move(shown));
    }
    r.list->setRows(rows);

    std::size_t members = 0;
    if (state.form == PassListState::Form::Paths) {
        r.list->setDescription({});
    } else {
        members = passMembers(pass(), r.which, kListLimit + 1).size();
        const QString count = members > kListLimit ? tr("more than %1 prims").arg(kListLimit)
                                                   : tr("%1 and what is under them").arg(primCount(members));
        r.list->setDescription(state.form == PassListState::Form::Expression
                                   ? tr("Expression: %1\nChooses %2.").arg(text(state.expression), count)
                                   : tr("Set up in a way that isn't a list, on the prim's collection. Chooses %1.").arg(count));
    }
    const bool list = state.form == PassListState::Form::Paths;
    r.add->setVisible(list);
    r.toList->setVisible(!list);
    r.toList->setEnabled(members > 0 && members <= kListLimit);
    if (r.section) r.section->setTitle(list ? QStringLiteral("%1 (%2)").arg(r.title).arg(rows.size()) : tr("%1 (expression)").arg(r.title));

    const QString note = noteFor(r.which, state);
    r.note->setText(note);
    r.note->setVisible(!note.isEmpty());
}

QString RenderPassTab::noteFor(PassList list, const PassListState& state) const {
    const UsdStageRefPtr stage = m_stage->usdStage();
    QStringList notes;
    if (list == PassList::Objects && passObjects(pass()) == PassObjects::Only) {
        std::vector<SdfPath> lights = passLights(stage, m_pass, true);
        std::erase_if(lights, [&](const SdfPath& path) { return passPrunes(stage, m_pass, path); });
        const std::size_t rendered = passLights(stage, m_pass).size();
        if (!lights.empty()) {
            notes << (rendered == 0 ? tr("Leaves out every light: the objects may render black.")
                                    : tr("Leaves out %1 of %2 lights.").arg(lights.size()).arg(lights.size() + rendered));
        }
    }
    if (list == PassList::Removed && !m_camera.IsEmpty() && passPrunes(stage, m_pass, m_camera)) {
        notes << tr("Removes the camera %1 it renders through: the pass can't be rendered.").arg(text(m_camera.GetString()));
    }
    int missing = 0;
    int instanced = 0;
    for (const SdfPath& path : state.paths) {
        const UsdPrim prim = stage->GetPrimAtPath(path);
        if (!prim) ++missing;
        if (prim && prim.IsInstanceProxy()) ++instanced;
    }
    if (missing > 0) notes << tr("Not in the stage: %1.").arg(missing);
    if (instanced > 0) notes << tr("Inside an instance, which renders as a whole: %1.").arg(instanced);
    return notes.join(QLatin1Char('\n'));
}

QString RenderPassTab::note(PassList list) const { return row(list).note->text(); }

void RenderPassTab::setObjects(PassObjects objects) {
    if (!pass() || objects == shownObjects()) return;
    m_edit(tr("Set Pass Objects"), [this, objects]() { return setPassObjects(pass(), objects); });
    m_exceptNothing = objects == PassObjects::Except;
    refresh();
}

void RenderPassTab::addPaths(PassList list, const std::vector<SdfPath>& paths) {
    const PassListState state = passList(pass(), list);
    if (!pass() || state.form != PassListState::Form::Paths) return;
    std::vector<SdfPath> all = state.paths;
    for (const SdfPath& path : paths) {
        if (path.IsPrimPath() && std::find(all.begin(), all.end(), path) == all.end()) all.push_back(path);
    }
    if (all.size() == state.paths.size()) return;
    m_edit(tr("Add to Render Pass"), [this, list, &all]() { return setPassPaths(pass(), list, all); });
    refresh();
}

void RenderPassTab::removePaths(PassList list, const std::vector<SdfPath>& paths) {
    const PassListState state = passList(pass(), list);
    if (!pass() || state.form != PassListState::Form::Paths) return;
    std::vector<SdfPath> left = state.paths;
    std::erase_if(left, [&paths](const SdfPath& path) { return std::find(paths.begin(), paths.end(), path) != paths.end(); });
    if (left.size() == state.paths.size()) return;
    // Everything Except stays chosen without its last row.
    if (list == PassList::Objects) m_exceptNothing = shownObjects() == PassObjects::Except;
    m_edit(tr("Remove from Render Pass"), [this, list, &left]() { return setPassPaths(pass(), list, left); });
    refresh();
}

void RenderPassTab::addAllLights() {
    if (!pass()) return;
    std::vector<SdfPath> lights = passLights(m_stage->usdStage(), m_pass, true);
    std::erase_if(lights, [this](const SdfPath& path) { return passPrunes(m_stage->usdStage(), m_pass, path); });
    addPaths(PassList::Objects, lights);
}

bool RenderPassTab::setExpression(PassList list, const std::string& expression) {
    bool set = false;
    m_edit(tr("Set Pass Expression"), [&]() { return set = setPassExpression(pass(), list, expression); });
    refresh();
    return set;
}

void RenderPassTab::editExpression(PassList list) {
    if (!pass()) return;
    bool ok = false;
    const QString given = QInputDialog::getText(this, tr("Path Expression"), tr("Paths, // for what is under one, and + or - between them:"),
                                                QLineEdit::Normal, text(passList(pass(), list).expression), &ok);
    if (!ok) return;
    if (!setExpression(list, given.toStdString())) {
        QMessageBox::warning(this, tr("Path Expression"), tr("USD can't read this expression:\n%1").arg(given));
    }
}

void RenderPassTab::selectMembers(PassList list) {
    if (!pass()) return;
    m_stageManager->setSelectedPaths(m_stage, passMembers(pass(), list, kCountLimit));
}

}  // namespace usdcc::render
