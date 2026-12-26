#pragma once

// Remote assets in the app's UI (docs/in-progress/REMOTE_ASSETS.md §10): Settings > Assets, the
// login dialog, Open Stage from URL, and what the library does shown in the window.

#include "usdcc/core/export.h"
#include "usdcc/core/settings.h"

#include <QString>

class QMainWindow;
class QWidget;

namespace usdcc::assets {
struct Config;
}

namespace usdcc::usd {

inline constexpr const char* kAssetEnvironmentKey = "Assets/environment";
inline constexpr const char* kAssetOfflineKey = "Assets/offline";
inline constexpr const char* kAssetCacheLimitKey = "Assets/cacheLimitGB";
inline constexpr const char* kAssetHttpHostsKey = "Assets/httpHosts";
inline constexpr const char* kAssetS3BucketsKey = "Assets/s3Buckets";
inline constexpr const char* kAssetClearCacheKey = "Assets/clearCache";  // a button
inline constexpr const char* kAssetEditServersKey = "Assets/editServers";  // a button: the Asset Servers editor

// Defines Settings > Assets and applies it to the asset library, now and whenever one
// changes. Before the first stage opens.
USDCC_USD_UI_API void defineAssetSettings(core::Settings& settings = core::Settings::instance());

// Downloads in `window`'s status bar while they run, and a toast when a stage asks for
// an HTTP host that isn't allowed. Once, when the window exists.
USDCC_USD_UI_API void installAssetActivity(QMainWindow* window);

// File > Open Stage from URL...: a webdav:// or https:// path, typed or pasted. Empty
// when cancelled.
USDCC_USD_UI_API QString askForAssetUrl(QWidget* parent);

// A path to show: a file's with the system's separators, a server's (webdav://,
// https://) as it is, and without the stack id a resolved one carries.
USDCC_USD_UI_API QString displayPath(const QString& path);

// Removes a saved login, after asking, with what uses it. True when it's gone.
USDCC_USD_UI_API bool forgetAssetLogin(QWidget* parent, const QString& credential,
                                       const usdcc::assets::Config* config = nullptr);

// The login form: a credential id's user and password, or token, into
// the system's credential store (Windows Credential Manager, or a Linux keyring). With `credential`, that
// one is filled in; with `scheme` "s3", it's an access key and its secret. The ids it
// offers are the saved ones and those of `config` (null: the default configuration), as
// is which are S3's. An empty password keeps the saved one. True when one was saved.
USDCC_USD_UI_API bool showAssetLoginDialog(QWidget* parent, const QString& credential = {}, const QString& scheme = {},
                                           const usdcc::assets::Config* config = nullptr);

}  // namespace usdcc::usd
