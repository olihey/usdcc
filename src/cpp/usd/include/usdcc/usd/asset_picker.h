#pragma once

// The asset picker (docs/in-progress/ASSET_PICKER.md): one dialog for choosing a file on disk or on
// a server that can be browsed, in place of the system file dialog where usdcc asks for a USD
// file or an asset path. Places (favourites, this PC, recent folders, each protocol's
// roots), a scheme dropdown with the path, and the folder's entries, listed on a worker
// thread.

#include "usdcc/core/export.h"
#include "usdcc/core/worker.h"

#include <pxr/pxr.h>
#include <pxr/usd/ar/resolverContext.h>
#include <pxr/usd/sdf/layer.h>

#include <QDialog>
#include <QElapsedTimer>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

class QComboBox;
class QLabel;
class QKeyEvent;
class QLineEdit;
class QMenu;
class QModelIndex;
class QPushButton;
class QRadioButton;
class QToolButton;
class QTreeWidget;

namespace usdcc::assets {
class Cancel;
}

namespace usdcc::ui {
class CategorySection;
}

namespace usdcc::usd {

class AssetBrowserView;
struct AssetEntry;

// A section of options under the picker's list (docs/in-progress/ASSET_PICKER.md §3.3): how the
// file chosen is opened or imported. The caller makes one and keeps it: the picker shows it in
// a section that opens and closes, tells it what is chosen, asks it before the choice is taken, and
// gives it back when it closes.
class USDCC_USD_UI_API AssetPickerOptionsPanel : public QWidget {
    Q_OBJECT

public:
    using QWidget::QWidget;

    // Names the section's state (open or closed) in usdcc.ini: "openStage", "import".
    virtual QString key() const = 0;
    // Whether the section is open before the user ever opened or closed it.
    virtual bool openAtFirst() const { return false; }
    // The files chosen so far: the list's selection, or the name typed. Empty for none yet.
    // Called as the choice changes and once more, with the files taken, before problem().
    virtual void setFiles(const QStringList& files) = 0;
    // What the closed section's header says: the options that aren't at their defaults
    // ("payloads off"). Empty when all are.
    virtual QString summary() const { return {}; }
    // Why the files chosen can't be taken with these options; empty when they can. Asked as
    // they're taken, so it may take a moment to find out.
    virtual QString problem() const { return {}; }
    // What of problem() is known at once, for the files chosen so far: while it's not empty
    // the picker shows it as a warning above its buttons and the accept button is off. Asked
    // on every change, so it does no work.
    virtual QString blocker() const { return {}; }

Q_SIGNALS:
    // An option changed: the header's summary is read again.
    void changed();
};

struct AssetPickerOptions {
    QString title;
    // "USD Files (*.usd *.usda *.usdc *.usdz)", ...; All Files is added when missing.
    QStringList filters;
    // A folder or file, on disk or on a server, to start in. Empty: the last folder used.
    QString start;
    // The stage's, so a server's path means its environment's servers.
    PXR_NS::ArResolverContext context;
    // When the result goes into a layer: offers Relative and Absolute, relative to it.
    PXR_NS::SdfLayerHandle anchorLayer;
    // A file to save to rather than one to open (docs/in-progress/ASSET_PICKER.md §5): a Save
    // button, New Folder, a question before replacing a file, and only places that can be written.
    // On a server the file goes to the first server of the stack that isn't read-only, which the
    // dialog names. A name without an extension gets the filter's first.
    bool save = false;
    // Several files may be chosen at once (pickAssets()): Shift and Ctrl/Cmd in the list.
    bool multiple = false;
    // Options for the file chosen, in a section under the list (§3.3); not for a save. With
    // one, pickAsset() shows the picker even when there is nothing to browse but the disk:
    // the system dialog has no room for them.
    QPointer<AssetPickerOptionsPanel> optionsPanel;
    // The accept button's text in place of Open: "Import".
    QString acceptLabel;
    // The label the list is filtered by at first, where the folder's server has it
    // (docs/done/REVISION_LABELS.md §4.3); empty: Any Label. Not for a save.
    QString label;
};

// --- Favourites (§3.1): folders, the user's own, in usdcc.ini -------------------------------

struct AssetFavorite {
    QString label;
    QString path;  // a folder: an absolute path on disk, or a server's logical path ending in '/'
};

USDCC_USD_UI_API std::vector<AssetFavorite> assetFavorites();
// False when it's a favourite already. `label` empty: the folder's name, with its parent's
// when another favourite has that name.
USDCC_USD_UI_API bool addAssetFavorite(const QString& folder, const QString& label = {});
USDCC_USD_UI_API bool removeAssetFavorite(const QString& folder);
USDCC_USD_UI_API bool renameAssetFavorite(const QString& folder, const QString& label);
// Moves it `delta` places (-1 up, 1 down) in the list.
USDCC_USD_UI_API bool moveAssetFavorite(const QString& folder, int delta);
USDCC_USD_UI_API bool isAssetFavorite(const QString& folder);
// One spelling of a folder: on disk absolute with forward slashes; on a server its logical
// path (no stack id) ending in '/'.
USDCC_USD_UI_API QString normalizedAssetFolder(const QString& folder);

// The folders files were last picked from, newest first.
USDCC_USD_UI_API QStringList recentAssetFolders();

// The dropdown's schemes, in order: "file", the ones a source can browse, then the rest
// OpenUSD has a resolver for (§3.2).
USDCC_USD_UI_API QStringList assetPickerSchemes();
// Whether pickAsset() shows the picker whatever is asked: some source can browse. Otherwise
// the system dialog, unless there are options to show (AssetPickerOptions::optionsPanel).
USDCC_USD_UI_API bool assetPickerAvailable();

// The file chosen, as it should be written: with an anchor layer, relative to it when
// the user asked for that and it's possible; else a file's absolute path or a server's
// logical path. Empty when cancelled.
USDCC_USD_UI_API QString pickAsset(QWidget* parent, const AssetPickerOptions& options);
// pickAsset() with AssetPickerOptions::multiple: every file chosen, in the list's order, each
// as it should be written. Empty when cancelled.
USDCC_USD_UI_API QStringList pickAssets(QWidget* parent, AssetPickerOptions options);
// pickAsset() for a file to save to (AssetPickerOptions::save): a path on disk or a server's
// logical path, asked about first when it exists. The system's save dialog when nothing can
// be browsed. Empty when cancelled.
USDCC_USD_UI_API QString pickSaveAsset(QWidget* parent, AssetPickerOptions options);
// `chosen` (a file's path or a server's) as written into `anchor`: relative when asked and
// possible (§4).
USDCC_USD_UI_API QString assetPathForChoice(const QString& chosen, const PXR_NS::SdfLayerHandle& anchor, bool relative);

class USDCC_USD_UI_API AssetPickerDialog : public QDialog {
    Q_OBJECT

public:
    explicit AssetPickerDialog(const AssetPickerOptions& options, QWidget* parent = nullptr);
    ~AssetPickerDialog() override;

    // The file chosen: a path on disk or a server's logical path. Empty until accepted.
    QString chosenFile() const { return m_chosen; }
    // As it should be written (see pickAsset()).
    QString result() const;
    // With AssetPickerOptions::multiple, each file chosen as it should be written; else
    // result() alone. Empty until accepted.
    QStringList results() const;

    // The folder shown: a path on disk, "" for this PC's drives, a server's folder
    // ("webdav://studio/chars/"), or a scheme's roots ("webdav://").
    QString location() const { return m_location; }
    void navigate(const QString& location);
    // While a folder is being listed.
    bool listing() const { return m_listing; }

    void accept() override;

    // For tests.
    QComboBox* schemeBox() const { return m_scheme; }
    QLineEdit* pathEdit() const { return m_path; }
    QToolButton* favoriteButton() const { return m_favorite; }
    QTreeWidget* placesView() const { return m_places; }
    AssetBrowserView* entriesView() const { return m_entries; }
    QLineEdit* fileNameEdit() const { return m_fileName; }
    QComboBox* filterBox() const { return m_filter; }
    QRadioButton* relativeButton() const { return m_relative; }
    // Which revision the file is written with (docs/done/ASSET_PATH_ACTIONS.md §4.2); shown for one
    // file whose path has revisions.
    QComboBox* revisionBox() const { return m_revision; }
    // The label filter (docs/done/REVISION_LABELS.md §4.3): Any Label, then the labels of the
    // folder's server; shown where it has a list of them. Null in the save mode.
    QComboBox* labelBox() const { return m_label; }
    QLabel* statusLabel() const { return m_status; }
    // The warning above the buttons: why the options panel doesn't take the files chosen.
    // Null without a panel.
    QLabel* optionsNoteLabel() const { return m_optionsNote; }
    QPushButton* acceptButton() const { return m_accept; }
    // The Options section (AssetPickerOptions::optionsPanel); null without a panel.
    usdcc::ui::CategorySection* optionsSection() const { return m_optionsSection; }
    // Opens or closes it, as its header does, the dialog growing or shrinking by its height.
    // `remember`: kept for the next picker with a panel of this key.
    void setOptionsOpen(bool open, bool remember = true);
    // The files the panel is told of: what Open would take as things are.
    QStringList chosenSoFar() const;
    // What chooses a file in place of the system's dialog (tests).
    void setSystemDialog(std::function<QString()> choose) { m_chooseWithSystem = std::move(choose); }
    // The System Dialog... button: with the options open, the file comes back here chosen;
    // else it's taken at once.
    void systemDialog();
    // Save mode: where a file saved in the folder shown goes, or why it can't.
    QString saveNote() const;
    // Save mode: a folder named `name` in the one shown, which is then shown. On a server it's
    // made when a file is saved in it, as a server makes the folders a file is written in.
    bool newFolder(const QString& name);
    // Save mode: what asks before a file is replaced; a message box unless set (tests).
    void setReplaceQuestion(std::function<bool(const QString& file)> ask) { m_askReplace = std::move(ask); }
    // What asks for a new favourite's name, offered `suggested`: the name, or a null string
    // to add none. An input dialog unless set (tests).
    void setFavoriteNameQuestion(std::function<QString(const QString& suggested)> ask) { m_askFavoriteName = std::move(ask); }
    // The folder above the one shown, which the list's ".." row goes to; null when there is none.
    QString parentLocation() const;
    // The right-click menu of an item of the list: Add to Favourites and Copy Path for a folder;
    // for a file the block and commands of its path (docs/done/ASSET_PATH_ACTIONS.md §5.4), which
    // have no stage to write in here. Nothing for the ".." row.
    void populateEntryMenu(QMenu* menu, const QModelIndex& index);

protected:
    // Enter goes through the accept button, which does nothing while it's disabled: the path
    // bar and the list's folders still take it then.
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct Listed;
    void buildPlaces();
    // With `loginCredential`, the error is a refusal a login may cure: a Log In button
    // under it opens the login dialog for that credential, and lists again after.
    void showEntries(const std::vector<Listed>& entries, const QString& error, const QString& loginCredential = {},
                     const QString& loginScheme = {});
    // A page of the folder, from `from` (empty: its start, in place of what's shown; else
    // added to it). While it has more, a Show More row under it asks for the next.
    void listOnWorker(const QString& location, const std::string& from = {});
    void pathEntered();
    void schemeChosen(int index);
    void goUp();
    // The ".." row, where there is a folder above.
    std::vector<AssetEntry> parentRow() const;
    // The list's rows that are widgets: the busy bar, Log In and Show More.
    QWidget* makeRowWidget(const QString& id, QWidget* parent);
    // Asks for a name, then makes `folder` a favourite under it.
    bool addFavoriteNamed(const QString& folder);
    void toggleFavorite();
    void updateFavoriteButton();
    void placesMenu(const QPoint& at);
    void updateOptionFiles();
    // The Revision choice, for the file Open would take now: kept as picked while it's that file.
    void updateRevisionChoice();
    // `chosen` pinned to the revision picked, when one was offered.
    QString withChosenRevision(const QString& chosen) const;
    // The label filter's entries, from what the server of the folder shown last said its labels
    // are; as they were while it's asked.
    void updateLabelFilter();
    // The label the list is filtered by; empty for Any Label.
    QString labelFilter() const;
    // `file` pinned to the filter's label, when it's a file of the filtered list without a pin.
    QString withFilterLabel(const QString& file) const;
    void updateOptionsTitle();
    // Shows the panel's blocker(), else `refused`, as the warning above the buttons, and
    // has the accept button off while there's a blocker.
    void updateOptionsNote(const QString& refused = {});
    // Tells the panel `files` are taken; false, with its reason in that warning, when it
    // refuses.
    bool optionsAllow(const QStringList& files);
    bool acceptCandidate(const QString& candidate, bool listed);
    bool acceptSave(const QString& candidate);
    void updateSaveNote();
    // Save is off where the folder shown can't take a file, unless a whole path is typed: that
    // one is checked when it's saved.
    void updateSaveButton();
    QString withDefaultSuffix(const QString& file) const;
    QString childOf(const QString& name) const;
    QStringList patterns() const;
    void setStatus(const QString& text);

    AssetPickerOptions m_options;
    QString m_location;
    QString m_chosen;
    QStringList m_chosenMany;  // AssetPickerOptions::multiple, when more than one was chosen
    bool m_listing = false;
    QElapsedTimer m_listingSince;
    // What a refused listing asks a login for.
    QString m_loginCredential;
    QString m_loginScheme;
    // A listing's answer counts while its folder is the one shown (its pages too).
    usdcc::core::Latest m_listings;
    usdcc::core::Latest::Ticket m_listingTicket;
    std::shared_ptr<usdcc::assets::Cancel> m_cancel;
    QStringList m_listedFiles;  // the files the shown listing has, by their full path
    std::vector<Listed> m_pages;  // the pages of the folder listed so far
    std::string m_next;           // where its next page starts; empty when that was all

    QComboBox* m_scheme = nullptr;
    QLineEdit* m_path = nullptr;
    QToolButton* m_favorite = nullptr;
    QTreeWidget* m_places = nullptr;
    AssetBrowserView* m_entries = nullptr;
    QLineEdit* m_fileName = nullptr;
    QComboBox* m_filter = nullptr;
    QRadioButton* m_relative = nullptr;
    QRadioButton* m_absolute = nullptr;
    QLabel* m_revisionLabel = nullptr;
    QComboBox* m_revision = nullptr;
    QString m_revisionOf;  // the file the choice is for; empty when none is offered
    QComboBox* m_label = nullptr;
    QString m_wantedLabel;     // AssetPickerOptions::label, until a server's list has been seen
    QStringList m_labelOrder;  // the labels of the folder's server, in its order
    QLabel* m_status = nullptr;
    QLabel* m_saveNote = nullptr;
    bool m_canSave = true;  // whether the folder shown takes files
    QPushButton* m_accept = nullptr;
    usdcc::ui::CategorySection* m_optionsSection = nullptr;
    QLabel* m_optionsNote = nullptr;
    int m_optionsHeight = 0;  // the section's, as the dialog's height last accounted for it
    std::function<QString()> m_chooseWithSystem;
    QToolButton* m_newFolder = nullptr;
    QStringList m_newFolders;  // on a server, made when something is saved in them
    std::function<bool(const QString&)> m_askReplace;
    std::function<QString(const QString&)> m_askFavoriteName;
};

}  // namespace usdcc::usd
