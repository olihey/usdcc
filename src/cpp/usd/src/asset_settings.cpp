#include "usdcc/usd/asset_settings.h"

#include "usdcc/core/worker.h"
#include "usdcc/ui/theme.h"

#include "usdcc/assets/activity.h"
#include "usdcc/assets/config.h"
#include "usdcc/assets/context.h"
#include "usdcc/assets/credentials.h"
#include "usdcc/assets/logins.h"
#include "usdcc/assets/disk_cache.h"
#include "usdcc/assets/lookup.h"
#include "usdcc/assets/paths.h"
#include "usdcc/core/log.h"
#include "usdcc/core/qt_text.h"
#include "usdcc/core/toast.h"
#include "usdcc/usd/asset_servers.h"
#include "usdcc/usd/asset_servers_editor.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace usdcc::usd {

namespace {

constexpr const char* kCategory = "Assets";

std::vector<std::string> splitHosts(const std::string& text) {
    std::vector<std::string> hosts;
    std::string current;
    for (const char c : text + ";") {
        if (c == ';' || c == ',' || c == ' ') {
            if (!current.empty()) hosts.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    return hosts;
}

// Trims the cache to its limit soon, away from the UI: once at start, and after the
// limit changes (not on every step of the spin box).
void trimCacheSoon() {
    QCoreApplication* app = QCoreApplication::instance();
    if (!app) return;
    static QPointer<QTimer> timer;
    if (!timer) {
        timer = new QTimer(app);
        timer->setSingleShot(true);
        timer->setInterval(1500);
        QObject::connect(timer, &QTimer::timeout, app, [app]() {
            usdcc::core::runOnWorker(
                app, {.category = "usdcc.assets", .what = "Trimming the asset cache"},
                [] {
                    // The configuration's limit with it, when the app sets none.
                    usdcc::assets::defaultContext();
                    usdcc::assets::DiskCache::shared().trim();
                },
                [](bool) {});
        });
    }
    timer->start();
}

// Settings > Assets > Clear Cache: asks, then removes the downloaded copies away from the UI.
void clearCache() {
    QWidget* parent = QApplication::activeWindow();
    usdcc::assets::DiskCache& cache = usdcc::assets::DiskCache::shared();
    const QString question =
        QObject::tr(
            "Remove every downloaded copy (%1) from %2?\n\nStages already open keep what they loaded; "
            "files are downloaded again when they are next needed.")
            .arg(usdcc::core::byteSizeText(qint64(cache.size())), QDir::toNativeSeparators(QString::fromStdString(
                                                                      usdcc::assets::toUtf8(cache.root()))));
    if (QMessageBox::question(parent, QObject::tr("Clear Cache"), question, QMessageBox::Yes | QMessageBox::Cancel,
                              QMessageBox::Cancel) != QMessageBox::Yes) {
        return;
    }
    usdcc::core::runOnWorker(
        qApp, {.category = "usdcc.assets", .what = "Clearing the asset cache"},
        [] { return usdcc::assets::DiskCache::shared().clear(); },
        [](const std::optional<usdcc::assets::DiskCache::Cleared>& result) {
            if (!result) return;  // the log says why
            const usdcc::assets::DiskCache::Cleared& cleared = *result;
            const core::ToastRequest toast{.kind = core::ToastKind::Success, .title = "Cache cleared"};
            std::string message = "Removed " + std::to_string(cleared.files) +
                                  (cleared.files == 1 ? " file (" : " files (") + usdcc::core::byteSizeText(qint64(cleared.bytes)).toStdString() + ").";
            if (cleared.kept) {
                message += " " + std::to_string(cleared.kept) +
                           (cleared.kept == 1 ? " is in use and stays." : " are in use and stay.");
            }
            USDCC_LOG_TOAST_AS(core::LogLevel::Info, "usdcc.assets", toast, "{}", message);
        });
}

void apply(core::Settings& settings, const std::string& key) {
    if (key.empty() || key == kAssetEnvironmentKey) {
        const std::string environment = settings.get<std::string>(kAssetEnvironmentKey);
        setPreferredAssetEnvironment(environment);
        // Kept, as it may come back with a source; said, as nothing else shows it.
        if (!environment.empty() && !hasAssetEnvironment(environment)) {
            USDCC_LOG_WARNING("usdcc.assets",
                              "Settings > Assets > Environment is '{}', which the asset configuration doesn't have: "
                              "stages open in the configuration's own choice instead.",
                              environment);
        }
    }
    if (key.empty() || key == kAssetOfflineKey) usdcc::assets::setOffline(settings.get<bool>(kAssetOfflineKey));
    if (key.empty() || key == kAssetCacheLimitKey) {
        // Left at its default, the configuration's "cacheLimitGB" decides, if it has one.
        std::optional<uint64_t> limit;
        if (!settings.isDefault(kAssetCacheLimitKey)) {
            limit = static_cast<uint64_t>(settings.get<double>(kAssetCacheLimitKey) * 1024.0 * 1024.0 * 1024.0);
        }
        usdcc::assets::DiskCache::shared().setLimit(limit);
        trimCacheSoon();
    }
    if (key.empty() || key == kAssetS3BucketsKey) {
        usdcc::assets::setExtraAllowedBuckets(splitHosts(settings.get<std::string>(kAssetS3BucketsKey)));
    }
    if (key.empty() || key == kAssetHttpHostsKey) {
        usdcc::assets::setExtraAllowedHosts(splitHosts(settings.get<std::string>(kAssetHttpHostsKey)));
        // A host refused this session may be on the list now.
        usdcc::assets::forgetHostAnswers();
    }
}

std::string environmentsText() {
    const std::vector<std::string> environments = assetEnvironments();
    const std::string byId = " A server is opened by its id (webdav://<id>/...) in any of yours, or with none.";
    if (environments.empty()) return "The configuration names no environments." + byId;
    std::string text = "The configuration's: ";
    for (size_t i = 0; i < environments.size(); ++i) text += (i ? ", " : "") + environments[i];
    return text + "." + byId;
}

core::Signal<const std::string&>::Connection& settingsConnection() {
    static core::Signal<const std::string&>::Connection connection;
    return connection;
}

// What the window shows of downloads and of files opened from the cache: one summary,
// refreshed a few times a second however many files there are. The resolving threads only
// count; a timer of the UI's shows it.
class StatusActivity : public usdcc::assets::ActivityListener, public std::enable_shared_from_this<StatusActivity> {
public:
    // On the UI thread. The timer is the window's, so nothing is shown once that is gone.
    void attach(QMainWindow* window) {
        m_timer = new QTimer(window);
        m_timer->setInterval(kRefresh);
        QObject::connect(m_timer, &QTimer::timeout, window, [self = weak_from_this(), window]() {
            if (const auto activity = self.lock()) activity->refresh(window);
        });
    }

    void started(const std::string& url) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        beginBatch();
        m_running.emplace(url, Amount{});
        m_latest = url;
    }
    bool advanced(const std::string& url, uint64_t done, uint64_t total) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_running.find(url);
        if (found != m_running.end()) found->second = {done, total};
        return true;
    }
    void finished(const std::string& url, usdcc::assets::Status status) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_running.find(url);
        if (found != m_running.end()) {
            if (status == usdcc::assets::Status::Ok) m_bytes += found->second.done;
            m_running.erase(found);
        }
        if (status == usdcc::assets::Status::Ok) {
            ++m_files;
        } else {
            ++m_failed;
            m_lastFailed = url;
        }
        m_lastFinished = std::chrono::steady_clock::now();
    }
    void fromCache(const std::string& url) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        beginBatch();
        ++m_cached;
        m_lastCached = url;
        m_lastFinished = std::chrono::steady_clock::now();
    }

private:
    static constexpr std::chrono::milliseconds kRefresh{200};
    // USD asks for one file after another: a pause shorter than this doesn't end a batch.
    static constexpr std::chrono::milliseconds kBatchEnds{1000};

    struct Amount {
        uint64_t done = 0;
        uint64_t total = 0;
    };

    static QString nameOf(const std::string& url) { return QFileInfo(QString::fromStdString(url)).fileName(); }
    static QString megabytes(uint64_t bytes) { return QString::number(double(bytes) / 1048576.0, 'f', 1); }

    void refresh(QMainWindow* window) {
        QString text;
        int timeout = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_running.empty() && std::chrono::steady_clock::now() - m_lastFinished >= kBatchEnds) {
                m_active = false;
                m_timer->stop();
                text = endText();
                timeout = m_failed ? 5000 : 2000;
            } else {
                text = runningText();
            }
        }
        window->statusBar()->showMessage(text, timeout);
    }

    // With m_mutex held. The first file of a batch is the only one the UI thread hears of
    // by itself.
    void beginBatch() {
        if (m_active) return;
        m_active = true;
        m_files = 0;
        m_failed = 0;
        m_cached = 0;
        m_bytes = 0;
        m_latest.clear();
        if (!qApp) return;
        QMetaObject::invokeMethod(
            qApp,
            [self = weak_from_this()]() {
                const auto activity = self.lock();
                if (activity && activity->m_timer) activity->m_timer->start();
            },
            Qt::QueuedConnection);
    }

    // The rest with m_mutex held too.
    QString cachedText() const {
        return m_cached ? QObject::tr(", %1 from the cache").arg(QString::number(m_cached)) : QString();
    }
    QString runningText() const {
        if (m_latest.empty()) {
            return QObject::tr("Opening from the cache: %1 %2, %3")
                .arg(QString::number(m_cached), m_cached == 1 ? QObject::tr("file") : QObject::tr("files"),
                     nameOf(m_lastCached));
        }
        if (m_files + m_failed == 0 && m_running.size() == 1) {
            const auto& [url, amount] = *m_running.begin();
            QString text = QObject::tr("Downloading %1").arg(nameOf(url));
            if (amount.total) {
                text += QObject::tr(" (%1 of %2 MB)").arg(megabytes(amount.done), megabytes(amount.total));
            } else if (amount.done) {
                text += QObject::tr(" (%1 MB)").arg(megabytes(amount.done));
            }
            return text + cachedText();
        }
        uint64_t bytes = m_bytes;
        for (const auto& [url, amount] : m_running) bytes += amount.done;
        QString text = QObject::tr("Downloading: %1 files done, %2 running (%3 MB)")
                           .arg(QString::number(m_files), QString::number(m_running.size()), megabytes(bytes));
        if (m_failed) text += QObject::tr(", %1 failed").arg(m_failed);
        return text + cachedText() + QStringLiteral(", ") + nameOf(m_latest);
    }
    QString endText() const {
        if (m_failed == 1) return QObject::tr("Couldn't download %1").arg(nameOf(m_lastFailed)) + cachedText();
        if (m_failed) {
            return QObject::tr("Couldn't download %1 files, the last %2").arg(QString::number(m_failed), nameOf(m_lastFailed)) +
                   cachedText();
        }
        if (m_latest.empty()) {
            if (m_cached == 1) return QObject::tr("Opened %1 from the cache").arg(nameOf(m_lastCached));
            return QObject::tr("Opened %1 files from the cache").arg(QString::number(m_cached));
        }
        if (m_files == 1) return QObject::tr("Downloaded %1").arg(nameOf(m_latest)) + cachedText();
        return QObject::tr("Downloaded %1 files (%2 MB)").arg(QString::number(m_files), megabytes(m_bytes)) + cachedText();
    }

    QPointer<QTimer> m_timer;  // only the UI thread's
    std::mutex m_mutex;
    bool m_active = false;  // from a batch's first file until the timer sees its end
    std::multimap<std::string, Amount> m_running;
    std::string m_latest;
    std::string m_lastFailed;
    std::string m_lastCached;
    int m_files = 0;
    int m_failed = 0;
    int m_cached = 0;  // opened from the cache, with no download
    uint64_t m_bytes = 0;
    std::chrono::steady_clock::time_point m_lastFinished;
};

}  // namespace

void defineAssetSettings(core::Settings& settings) {
    using core::SettingType;
    const std::string config = usdcc::assets::toUtf8(usdcc::assets::Config::defaultPath());
    settings.define({.key = kAssetEnvironmentKey,
                     .category = kCategory,
                     .group = "Servers",
                     .label = "Environment",
                     .description = "Which servers a path such as webdav://studio/... means, and in which order: TEST "
                                    "over PROD, say. Empty for the configuration's own choice, which one the configuration "
                                    "doesn't have gives too. The Options of File > Open Stage "
                                    "can open one stage in another. " +
                                    environmentsText() + " The servers are in " + config + ".",
                     .type = SettingType::String,
                     .defaultValue = std::string()});
    settings.define({.key = kAssetEditServersKey,
                     .category = kCategory,
                     .group = "Servers",
                     .label = "Servers and environments",
                     .description = "The servers, the environments and their stacks, and the web hosts, as " + config +
                                    " has them (also Edit > Asset Servers...).",
                     .type = SettingType::Action,
                     .defaultValue = std::string("Edit Asset Servers..."),
                     .action = []() { showAssetServersEditor(QApplication::activeWindow()); }});
    settings.define({.key = kAssetOfflineKey,
                     .category = kCategory,
                     .group = "Servers",
                     .label = "Work offline",
                     .description = "Asks no server: files on a server open from the copies already downloaded, and "
                                    "the rest are missing.",
                     .type = SettingType::Bool,
                     .defaultValue = false});
    settings.define({.key = kAssetHttpHostsKey,
                     .category = kCategory,
                     .group = "Web",
                     .label = "Allowed hosts",
                     .description = "The hosts a stage may load http:// and https:// files from, separated by ';': a "
                                    "name (assets.example.com), every host under one (*.studio.local), or * for any. "
                                    "A stage can name any address, so others are refused.",
                     .type = SettingType::String,
                     .defaultValue = std::string()});
    settings.define({.key = kAssetS3BucketsKey,
                     .category = kCategory,
                     .group = "S3",
                     .label = "Allowed buckets",
                     .description = "The buckets a stage may name by themselves, as s3://<bucket>/..., separated by "
                                    "';': a name, or a pattern with * (studio-*). A signed request tells a bucket's "
                                    "owner who sent it, so others are refused. A bucket you open yourself is allowed "
                                    "until you quit, and S3 servers named in the configuration need nothing here.",
                     .type = SettingType::String,
                     .defaultValue = std::string()});
    settings.define({.key = kAssetCacheLimitKey,
                     .category = kCategory,
                     .group = "Cache",
                     .label = "Cache size (GB)",
                     .description = "How much the downloaded copies may take on disk. Those used longest ago go first. "
                                    "Left at 20, the configuration's \"cacheLimitGB\" decides when it has one. "
                                    "They are in " +
                                    usdcc::assets::toUtf8(usdcc::assets::DiskCache::shared().root()) + ".",
                     .type = SettingType::Float,
                     .defaultValue = 20.0,
                     .minimum = 0.5,
                     .maximum = 10000.0});
    settings.define({.key = kAssetClearCacheKey,
                     .category = kCategory,
                     .group = "Cache",
                     .label = "Downloaded copies",
                     .description = "Removes them all, but none a stage has open right now.",
                     .type = SettingType::Action,
                     .defaultValue = std::string("Clear Cache"),
                     .action = clearCache});
    apply(settings, {});
    settingsConnection() = settings.changed.connect([&settings](const std::string& key) {
        if (key.rfind("Assets/", 0) == 0) apply(settings, key);
    });
}

void installAssetActivity(QMainWindow* window) {
    const auto activity = std::make_shared<StatusActivity>();
    activity->attach(window);
    usdcc::assets::setActivityListener(activity);
    // Asked from whichever thread resolves, which may be one the UI thread waits for:
    // so no question, but a note, once per host, and no.
    usdcc::assets::setHostCallback([](const std::string& host) {
        static std::mutex mutex;
        static std::set<std::string> told;
        bool first = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            first = told.insert(host).second;
        }
        if (first) {
            USDCC_LOG_TOAST_STICKY(core::LogLevel::Warning, "usdcc.assets",
                                   "A stage asked for files from {}, which isn't an allowed host. To allow it, add it "
                                   "in Settings > Assets > Allowed hosts, then reload the stage.",
                                   host);
        }
        return usdcc::assets::HostAnswer::No;
    });
    usdcc::assets::setBucketRefusedCallback([](const std::string& bucket) {
        static std::mutex mutex;
        static std::set<std::string> told;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!told.insert(bucket).second) return;
        }
        USDCC_LOG_TOAST_STICKY(core::LogLevel::Warning, "usdcc.assets",
                               "A stage asked for files from the S3 bucket {}, which isn't an allowed bucket. To allow "
                               "it, add it in Settings > Assets > Allowed buckets, then reload the stage.",
                               bucket);
    });
}

QString displayPath(const QString& path) {
    const std::string text = path.toStdString();
    if (isLocalAssetPath(text)) return QDir::toNativeSeparators(path);
    return QString::fromStdString(displayAssetPath(text));
}

QString askForAssetUrl(QWidget* parent) {
    bool ok = false;
    const QString url =
        QInputDialog::getText(parent, QObject::tr("Open Stage from URL"),
                              QObject::tr("A stage on a server, such as webdav://studio/shots/s010.usda, "
                                          "s3://bucket/shots/s010.usda or https://example.com/scene.usdz:"),
                              QLineEdit::Normal, QString(), &ok)
            .trimmed();
    return ok ? url : QString();
}

bool forgetAssetLogin(QWidget* parent, const QString& credential, const usdcc::assets::Config* config) {
    QStringList uses;
    for (const usdcc::assets::KnownLogin& login :
         usdcc::assets::knownLogins(config ? *config : *usdcc::assets::defaultConfig())) {
        if (login.id != credential.toStdString()) continue;
        for (const std::string& use : login.uses) uses << QString::fromStdString(use);
    }
    QString question = QObject::tr("Forget the login saved as '%1'? This can't be undone.").arg(credential);
    if (!uses.isEmpty()) question += QObject::tr("\n\nUsed by %1.").arg(uses.join(QStringLiteral(", ")));
    if (QMessageBox::question(parent, QObject::tr("Forget Login"), question) != QMessageBox::Yes) return false;
    if (!usdcc::assets::forgetStoredCredential(credential.toStdString())) {
        QMessageBox::warning(parent, QObject::tr("Forget Login"),
                             QObject::tr("The login '%1' couldn't be removed.").arg(credential));
        return false;
    }
    usdcc::assets::forgetLookups();
    return true;
}

bool showAssetLoginDialog(QWidget* parent, const QString& credential, const QString& scheme,
                          const usdcc::assets::Config* config) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Asset Server Login"));
    dialog.setObjectName(QStringLiteral("assetLoginDialog"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* intro = new QLabel(QObject::tr("Saved in %1, under the credential id the asset "
                                         "configuration names for a server. For a server opened by its address "
                                         "(webdav://192.168.1.5:5000/...), the address: 192.168.1.5, or "
                                         "192.168.1.5:5000 for that port only. For S3, an access key; the ids aws "
                                         "and aws:<profile> come from AWS's own files instead.")
                                 .arg(QString::fromStdString(usdcc::assets::credentialStoreName())),
                             &dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* form = new QFormLayout();
    auto* id = new QComboBox(&dialog);
    id->setObjectName(QStringLiteral("credentialId"));
    id->setEditable(true);
    std::set<std::string> ids;
    // An S3 server's: an access key ID and its secret, not a user and password.
    auto s3Ids = std::make_shared<std::set<std::string>>();
    // An asset server's: a token. What a login not saved yet starts as, since a user and
    // password there is refused.
    auto tokenIds = std::make_shared<std::set<std::string>>();
    for (const usdcc::assets::KnownLogin& login :
         usdcc::assets::knownLogins(config ? *config : *usdcc::assets::defaultConfig())) {
        // AWS's own lookup (docs/done/S3_RESOLVER.md §4.2): nothing to save here.
        if (login.aws) continue;
        ids.insert(login.id);
        if (login.s3) s3Ids->insert(login.id);
        if (login.token) tokenIds->insert(login.id);
    }
    if (!credential.isEmpty()) {
        ids.insert(credential.toStdString());
        if (scheme == QLatin1String("s3")) s3Ids->insert(credential.toStdString());
        if (scheme == QLatin1String("usdcc")) tokenIds->insert(credential.toStdString());
    }
    for (const std::string& each : ids) id->addItem(QString::fromStdString(each));
    // Without one, a new login: the first of the list would be overwritten by accident.
    id->setCurrentText(credential);
    form->addRow(QObject::tr("Credential:"), id);

    auto* userMode = new QRadioButton(QObject::tr("User and password"), &dialog);
    auto* tokenMode = new QRadioButton(QObject::tr("Token"), &dialog);
    userMode->setObjectName(QStringLiteral("credentialUserMode"));
    tokenMode->setObjectName(QStringLiteral("credentialTokenMode"));
    userMode->setChecked(true);
    auto* user = new QLineEdit(&dialog);
    user->setObjectName(QStringLiteral("credentialUser"));
    auto* secret = new QLineEdit(&dialog);
    secret->setObjectName(QStringLiteral("credentialSecret"));
    secret->setEchoMode(QLineEdit::Password);
    form->addRow(userMode);
    form->addRow(QObject::tr("User:"), user);
    form->addRow(tokenMode);
    form->addRow(QObject::tr("Password or token:"), secret);
    layout->addLayout(form);
    auto* problem = new QLabel(&dialog);
    problem->setObjectName(QStringLiteral("credentialProblem"));
    problem->setWordWrap(true);
    problem->setStyleSheet(
        QStringLiteral("color: %1;").arg(usdcc::ui::theme::color(usdcc::ui::theme::Token::Error).name()));
    problem->hide();
    layout->addWidget(problem);
    QObject::connect(tokenMode, &QRadioButton::toggled, user, [user](bool token) { user->setEnabled(!token); });
    const auto showStored = [id, user, secret, form, userMode, tokenMode, s3Ids, tokenIds]() {
        const std::string credentialId = id->currentText().trimmed().toStdString();
        const bool s3 = s3Ids->count(credentialId) > 0;
        if (auto* label = qobject_cast<QLabel*>(form->labelForField(user))) {
            label->setText(s3 ? QObject::tr("Access key ID:") : QObject::tr("User:"));
        }
        if (auto* label = qobject_cast<QLabel*>(form->labelForField(secret))) {
            label->setText(s3 ? QObject::tr("Secret access key:") : QObject::tr("Password or token:"));
        }
        userMode->setVisible(!s3);
        tokenMode->setVisible(!s3);
        const std::optional<usdcc::assets::Credential> stored = usdcc::assets::storedCredential(credentialId);
        secret->clear();
        secret->setPlaceholderText(stored ? QObject::tr("saved; leave empty to keep it") : QString());
        user->setText(stored ? QString::fromStdString(stored->user) : QString());
        const bool token = stored ? !stored->token.empty() : tokenIds->count(credentialId) > 0;
        (!s3 && token ? tokenMode : userMode)->setChecked(true);
    };
    QObject::connect(id, &QComboBox::currentTextChanged, &dialog, showStored);
    showStored();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    QPushButton* forget = buttons->addButton(QObject::tr("Forget"), QDialogButtonBox::DestructiveRole);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto updateForget = [id, forget]() {
        forget->setEnabled(usdcc::assets::storedCredential(id->currentText().trimmed().toStdString()).has_value());
    };
    QObject::connect(id, &QComboBox::currentTextChanged, forget, updateForget);
    updateForget();
    QObject::connect(forget, &QPushButton::clicked, &dialog, [&dialog, id, config]() {
        if (forgetAssetLogin(&dialog, id->currentText().trimmed(), config)) dialog.reject();
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, id, user, secret, tokenMode, problem]() {
        const auto refuse = [problem](const QString& why) {
            problem->setText(why);
            problem->show();
        };
        const std::string credentialId = id->currentText().trimmed().toStdString();
        if (credentialId.empty()) return refuse(QObject::tr("Which credential? It needs an id."));
        if (usdcc::assets::isAwsCredential(credentialId)) {
            return refuse(QObject::tr("The ids aws and aws:<profile> come from AWS's own files."));
        }
        const std::optional<usdcc::assets::Credential> stored = usdcc::assets::storedCredential(credentialId);
        usdcc::assets::Credential loginCredential;
        if (tokenMode->isChecked()) {
            loginCredential.token = secret->text().toStdString();
            // The field starts empty: left so, what is saved stays.
            if (loginCredential.token.empty() && stored) loginCredential.token = stored->token;
            if (loginCredential.token.empty()) return refuse(QObject::tr("The token is missing."));
        } else {
            loginCredential.user = user->text().trimmed().toStdString();
            loginCredential.password = secret->text().toStdString();
            if (loginCredential.password.empty() && stored) loginCredential.password = stored->password;
            // Without a user it would be read back as a token.
            if (loginCredential.user.empty()) return refuse(QObject::tr("The user is missing."));
            if (loginCredential.password.empty()) return refuse(QObject::tr("The password is missing."));
        }
        std::string error;
        if (!usdcc::assets::storeCredential(credentialId, loginCredential, &error)) {
            return refuse(QObject::tr("It couldn't be saved: %1").arg(QString::fromStdString(error)));
        }
        // What servers answered without it is forgotten, so the next resolve asks again.
        usdcc::assets::forgetLookups();
        dialog.accept();
    });
    dialog.setMinimumWidth(420);
    return dialog.exec() == QDialog::Accepted;
}

}  // namespace usdcc::usd
