#pragma once

// Text, paths and sizes as QString: the small conversions every Qt file needs, in one
// place so they behave the same everywhere (docs/CODE_ASSESSMENT.md §2.3).
//
// Header-only and Qt Core only. usdcc_core itself doesn't link Qt: only code that
// already does (usdcc_ui, usdcc_usd_ui, usdcc_render, the app, the node) includes this.

#include <QCoreApplication>
#include <QString>
#include <QtGlobal>

#include <algorithm>
#include <filesystem>
#include <string>

namespace usdcc::core {

// UTF-8 text as a QString.
inline QString qs(const std::string& text) { return QString::fromStdString(text); }

// A path as a QString with '/' between its parts on every platform, as Qt's own paths
// are (QDir, QFileInfo, QFileDialog). For a path shown to the user on Windows, wrap it
// in QDir::toNativeSeparators. No other change: "a/../b" stays as it is (QDir::cleanPath).
inline QString toQString(const std::filesystem::path& path) { return QString::fromStdU16String(path.generic_u16string()); }

// A QString as a path, read as UTF-16, so any character survives on Windows too.
inline std::filesystem::path toPath(const QString& text) { return std::filesystem::path(text.toStdU16String()); }

// A file or download size, counted in 1024s: "12 KB" (never less than 1 KB for a
// non-empty file), "1.6 MB" below 10 MB, "214 MB", "1.6 GB".
inline QString byteSizeText(qint64 bytes) {
    constexpr double kKilo = 1024.0;
    if (bytes <= 0) return QStringLiteral("0 KB");
    const double megabytes = static_cast<double>(bytes) / (kKilo * kKilo);
    if (megabytes >= kKilo) return QStringLiteral("%1 GB").arg(megabytes / kKilo, 0, 'f', 1);
    if (megabytes >= 10.0) return QStringLiteral("%1 MB").arg(megabytes, 0, 'f', 0);
    if (megabytes >= 1.0) return QStringLiteral("%1 MB").arg(megabytes, 0, 'f', 1);
    return QStringLiteral("%1 KB").arg(std::max<qint64>(1, bytes / 1024));
}

}  // namespace usdcc::core

// A tr() for a file of free functions, which has no QObject class to take one from:
//
//   namespace {
//   USDCC_DECLARE_TR_FUNCTION("usdcc::usd::prim_actions")
//   }
//
// The context is what a translation would be filed under; usdcc ships none yet.
#define USDCC_DECLARE_TR_FUNCTION(context)                                                                  \
    [[maybe_unused]] QString tr(const char* sourceText, const char* disambiguation = nullptr, int n = -1) { \
        return QCoreApplication::translate(context, sourceText, disambiguation, n);                         \
    }
