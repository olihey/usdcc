#include "usdcc/usd/thumbnail_cache.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QSaveFile>
#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <utility>
#include <vector>

namespace usdcc::usd {

namespace {

const QString kRecordKey = QStringLiteral("usdccSource");

QString recordOf(const ThumbnailSource& source) {
    const QString text = QStringLiteral("%1|%2|%3|%4").arg(source.generator).arg(source.size).arg(source.modified, 0, 'f', 0).arg(source.path);
    // Encoded, as Qt reads a PNG's texts back with their spaces and colons changed.
    return QString::fromLatin1(QUrl::toPercentEncoding(text));
}

// A part of a path as a file name every system takes: a server's may have a ':' or a '?'.
QString asFileName(const QString& part) {
    static const QString kRefused = QStringLiteral("<>:\"|?*\\%");
    QString name;
    for (const QChar each : part) {
        if (each.unicode() < 32 || kRefused.contains(each)) {
            name += QStringLiteral("%") + QStringLiteral("%1").arg(uint(each.unicode()), 2, 16, QLatin1Char('0')).toUpper();
        } else {
            name += each;
        }
    }
    // "..", and what Windows drops from a name's end.
    if (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) name += QLatin1Char('%');
    return name;
}

std::vector<QFileInfo> filesIn(const QString& folder) {
    std::vector<QFileInfo> files;
    QDirIterator each(folder, {QStringLiteral("*.png")}, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (each.hasNext()) files.push_back(each.nextFileInfo());
    return files;
}

}  // namespace

QString ThumbnailCache::fileFor(const QString& path) const {
    const qsizetype scheme = path.indexOf(QStringLiteral("://"));
    QStringList parts = path.mid(scheme < 0 ? 0 : scheme + 3).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const QString name = parts.isEmpty() ? QString() : asFileName(parts.takeLast());
    QString file = m_folder + QLatin1Char('/') + (scheme < 0 ? QStringLiteral("local") : asFileName(path.left(scheme)));
    for (const QString& part : parts) file += QLatin1Char('/') + asFileName(part);
    return file + QStringLiteral("/.asset_info/") + name + QStringLiteral(".png");
}

QImage ThumbnailCache::read(const ThumbnailSource& source) const {
    QImageReader reader(fileFor(source.path), "png");
    if (!reader.canRead() || reader.text(kRecordKey) != recordOf(source)) return {};
    return reader.read();
}

bool ThumbnailCache::write(const ThumbnailSource& source, const QImage& image) const {
    const QString path = fileFor(source.path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QImage recorded = image;
    recorded.setText(kRecordKey, recordOf(source));
    // In place at once, so that another usdcc never reads half of one.
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && recorded.save(&file, "PNG") && file.commit();
}

void ThumbnailCache::trim() const {
    std::vector<QFileInfo> files = filesIn(m_folder);
    quint64 bytes = 0;
    for (const QFileInfo& file : files) bytes += quint64(file.size());
    if (bytes <= m_limit) return;
    std::sort(files.begin(), files.end(), [](const QFileInfo& a, const QFileInfo& b) { return a.lastModified() < b.lastModified(); });
    for (const QFileInfo& file : files) {
        if (bytes <= m_limit) break;
        if (QFile::remove(file.filePath())) bytes -= quint64(file.size());
    }
}

ThumbnailCache::Contents ThumbnailCache::contents() const {
    Contents contents;
    for (const QFileInfo& file : filesIn(m_folder)) {
        ++contents.files;
        contents.bytes += quint64(file.size());
    }
    return contents;
}

ThumbnailCache::Contents ThumbnailCache::clear() const {
    Contents removed;
    for (const QFileInfo& file : filesIn(m_folder)) {
        if (!QFile::remove(file.filePath())) continue;
        ++removed.files;
        removed.bytes += quint64(file.size());
    }
    // The empty folders; one that something was written to since stays.
    QStringList folders;
    QDirIterator each(m_folder, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (each.hasNext()) folders << each.next();
    std::sort(folders.begin(), folders.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
    for (const QString& folder : folders) QDir().rmdir(folder);
    return removed;
}

}  // namespace usdcc::usd
