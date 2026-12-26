#pragma once

// A .zip written and unpacked (docs/in-progress/STAGE_PACKAGE.md §3): what a package is handed over
// in. Deflated, but for the files that are compressed already, and Zip64 where a file or the
// archive is past 4 GB, which OpenUSD's own zip writer (the one a .usdz is made with) can't do.

#include "usdcc/core/export.h"

#include <QString>

#include <memory>

namespace usdcc::usd {

// Writes an archive file by file. One that is let go before finish() is removed.
class USDCC_USD_UI_API ZipArchiveWriter {
public:
    // Makes the file at `path`, replacing one that is there.
    explicit ZipArchiveWriter(const QString& path);
    ~ZipArchiveWriter();
    ZipArchiveWriter(const ZipArchiveWriter&) = delete;
    ZipArchiveWriter& operator=(const ZipArchiveWriter&) = delete;

    // False when the file couldn't be made, or once writing to it failed.
    bool isOpen() const;
    // The file on disk at `file`, as `name` in the archive: a path with `/`. False, with why
    // in `error`, when it can't be read or written.
    bool add(const QString& file, const QString& name, QString* error = nullptr);
    // Writes the archive's directory and closes it. Nothing can be added afterwards.
    bool finish(QString* error = nullptr);

private:
    struct State;
    std::unique_ptr<State> m_state;
};

// Unpacks the archive at `archive` into `folder`, which is made. Stored and deflated files
// only, and none whose name leads out of the folder: such an archive is refused whole.
// False, with why in `error`, when it can't.
USDCC_USD_UI_API bool unzip(const QString& archive, const QString& folder, QString* error = nullptr);

}  // namespace usdcc::usd
