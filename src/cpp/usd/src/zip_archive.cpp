#include "usdcc/usd/zip_archive.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QObject>
#include <QSet>

#include <zlib.h>

#include <algorithm>
#include <cstdint>

namespace usdcc::usd {

namespace {

constexpr quint32 kLocalSignature = 0x04034b50;
constexpr quint32 kCentralSignature = 0x02014b50;
constexpr quint32 kEndSignature = 0x06054b50;
constexpr quint32 kEnd64Signature = 0x06064b50;
constexpr quint32 kLocator64Signature = 0x07064b50;
constexpr quint16 kZip64Extra = 0x0001;
constexpr quint16 kUtf8Names = 0x0800;
constexpr quint16 kEncrypted = 0x0001;
constexpr quint16 kStored = 0;
constexpr quint16 kDeflated = 8;
constexpr qint64 kMax32 = 0xFFFFFFFFLL;
constexpr qint64 kMax16 = 0xFFFF;
// A file from this size on gets 64-bit sizes: deflate can make a file a little bigger, and
// which sizes a file has is decided before it is read.
constexpr qint64 kBigFile = 0xF0000000LL;
constexpr qint64 kChunk = 1 << 20;
constexpr int kLocalHeaderSize = 30;
constexpr int kCentralHeaderSize = 46;
constexpr int kEndSize = 22;

void put16(QByteArray* out, quint16 value) {
    out->append(char(value & 0xFF));
    out->append(char((value >> 8) & 0xFF));
}

void put32(QByteArray* out, quint32 value) {
    for (int shift = 0; shift < 32; shift += 8) out->append(char((value >> shift) & 0xFF));
}

void put64(QByteArray* out, quint64 value) {
    for (int shift = 0; shift < 64; shift += 8) out->append(char((value >> shift) & 0xFF));
}

quint64 get(const QByteArray& in, qsizetype at, int bytes) {
    quint64 value = 0;
    for (int i = 0; i < bytes; ++i) value |= quint64(quint8(in[at + i])) << (8 * i);
    return value;
}

quint16 get16(const QByteArray& in, qsizetype at) { return quint16(get(in, at, 2)); }
quint32 get32(const QByteArray& in, qsizetype at) { return quint32(get(in, at, 4)); }
qint64 get64(const QByteArray& in, qsizetype at) { return qint64(get(in, at, 8)); }

quint32 clamp32(qint64 value) { return quint32(std::min(value, kMax32)); }

// Whether deflating a file of this name is time spent for nothing.
bool compressedAlready(const QString& name) {
    static const QSet<QString> suffixes = {
        QStringLiteral("usdc"),
        QStringLiteral("usdz"),
        QStringLiteral("png"),
        QStringLiteral("jpg"),
        QStringLiteral("jpeg"),
        QStringLiteral("exr"),
        QStringLiteral("avif"),
        QStringLiteral("webp"),
        QStringLiteral("tx"),
        QStringLiteral("ktx"),
        QStringLiteral("ktx2"),
        QStringLiteral("vdb"),
        QStringLiteral("abc"),
        QStringLiteral("m4a"),
        QStringLiteral("mp3"),
        QStringLiteral("mp4"),
        QStringLiteral("mov"),
        QStringLiteral("zip"),
        QStringLiteral("gz"),
    };
    return suffixes.contains(QFileInfo(name).suffix().toLower());
}

struct Entry {
    QByteArray name;
    quint16 method = kStored;
    quint16 time = 0;
    quint16 date = 0;
    quint32 crc = 0;
    qint64 packed = 0;
    qint64 size = 0;
    qint64 offset = 0;
    bool big = false;  // its sizes are 64-bit in its local header
};

}  // namespace

struct ZipArchiveWriter::State {
    QFile out;
    QList<Entry> entries;
    bool failed = false;
    bool finished = false;

    bool write(const QByteArray& bytes) { return out.write(bytes) == bytes.size(); }
    bool write(const char* bytes, qint64 count) { return out.write(bytes, count) == count; }
};

ZipArchiveWriter::ZipArchiveWriter(const QString& path) : m_state(std::make_unique<State>()) {
    m_state->out.setFileName(path);
    m_state->failed = !m_state->out.open(QIODevice::WriteOnly | QIODevice::Truncate);
}

ZipArchiveWriter::~ZipArchiveWriter() {
    if (m_state->finished) return;
    m_state->out.close();
    m_state->out.remove();
}

bool ZipArchiveWriter::isOpen() const { return !m_state->failed && !m_state->finished; }

bool ZipArchiveWriter::add(const QString& file, const QString& name, QString* error) {
    State& s = *m_state;
    const auto fail = [&s, error](const QString& why) {
        s.failed = true;
        if (error) *error = why;
        return false;
    };
    if (!isOpen()) return fail(QObject::tr("The archive isn't open"));
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly)) return fail(QObject::tr("%1 can't be read: %2").arg(file, in.errorString()));

    Entry entry;
    entry.name = name.toUtf8();
    if (entry.name.isEmpty() || entry.name.size() > kMax16) return fail(QObject::tr("%1 is no name for a file in a .zip").arg(name));
    entry.size = in.size();
    entry.big = entry.size >= kBigFile;
    entry.method = entry.size == 0 || compressedAlready(name) ? kStored : kDeflated;
    entry.offset = s.out.pos();
    const QDateTime modified = QFileInfo(file).lastModified();
    if (modified.isValid() && modified.date().year() >= 1980) {
        const QDate day = modified.date();
        const QTime clock = modified.time();
        entry.time = quint16((clock.hour() << 11) | (clock.minute() << 5) | (clock.second() / 2));
        entry.date = quint16(((day.year() - 1980) << 9) | (day.month() << 5) | day.day());
    } else {
        entry.date = quint16((1 << 5) | 1);
    }

    // The header, its checksum and sizes filled in once the file has been read.
    QByteArray header;
    put32(&header, kLocalSignature);
    put16(&header, quint16(entry.big ? 45 : 20));
    put16(&header, kUtf8Names);
    put16(&header, entry.method);
    put16(&header, entry.time);
    put16(&header, entry.date);
    put32(&header, 0);
    put32(&header, quint32(entry.big ? kMax32 : 0));
    put32(&header, quint32(entry.big ? kMax32 : 0));
    put16(&header, quint16(entry.name.size()));
    put16(&header, quint16(entry.big ? 20 : 0));
    header.append(entry.name);
    if (entry.big) {
        put16(&header, kZip64Extra);
        put16(&header, 16);
        put64(&header, 0);
        put64(&header, 0);
    }
    if (!s.write(header)) return fail(QObject::tr("Writing the archive failed: %1").arg(s.out.errorString()));

    z_stream stream{};
    const bool deflating = entry.method == kDeflated;
    if (deflating && deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return fail(QObject::tr("The archive can't be compressed"));
    }
    struct End {
        z_stream* open;
        ~End() {
            if (open) deflateEnd(open);
        }
    } end{deflating ? &stream : nullptr};
    QByteArray input(kChunk, Qt::Uninitialized);
    QByteArray output(kChunk, Qt::Uninitialized);
    uLong crc = crc32(0L, Z_NULL, 0);
    qint64 read = 0;
    for (;;) {
        const qint64 count = in.read(input.data(), input.size());
        if (count < 0) return fail(QObject::tr("%1 can't be read: %2").arg(file, in.errorString()));
        read += count;
        const bool last = count == 0;
        crc = crc32(crc, reinterpret_cast<const Bytef*>(input.constData()), uInt(count));
        if (!deflating) {
            if (last) break;
            if (!s.write(input.constData(), count)) return fail(QObject::tr("Writing the archive failed: %1").arg(s.out.errorString()));
            entry.packed += count;
            continue;
        }
        stream.next_in = reinterpret_cast<Bytef*>(input.data());
        stream.avail_in = uInt(count);
        int status = Z_OK;
        do {
            stream.next_out = reinterpret_cast<Bytef*>(output.data());
            stream.avail_out = uInt(output.size());
            status = deflate(&stream, last ? Z_FINISH : Z_NO_FLUSH);
            if (status == Z_STREAM_ERROR) return fail(QObject::tr("%1 can't be compressed").arg(file));
            const qint64 made = output.size() - qint64(stream.avail_out);
            if (made > 0 && !s.write(output.constData(), made)) {
                return fail(QObject::tr("Writing the archive failed: %1").arg(s.out.errorString()));
            }
            entry.packed += made;
        } while (stream.avail_out == 0 || (last && status != Z_STREAM_END));
        if (last) break;
    }
    // One that grew while it was read no longer fits the sizes its header was made for.
    if (read != entry.size) return fail(QObject::tr("%1 changed while it was read").arg(file));
    entry.crc = quint32(crc);

    QByteArray sizes;
    put32(&sizes, entry.crc);
    if (!entry.big) {
        put32(&sizes, quint32(entry.packed));
        put32(&sizes, quint32(entry.size));
    }
    const qint64 after = s.out.pos();
    bool patched = s.out.seek(entry.offset + 14) && s.write(sizes);
    if (patched && entry.big) {
        QByteArray wide;
        put64(&wide, quint64(entry.size));
        put64(&wide, quint64(entry.packed));
        patched = s.out.seek(entry.offset + kLocalHeaderSize + entry.name.size() + 4) && s.write(wide);
    }
    if (!patched || !s.out.seek(after)) return fail(QObject::tr("Writing the archive failed: %1").arg(s.out.errorString()));
    s.entries << entry;
    return true;
}

bool ZipArchiveWriter::finish(QString* error) {
    State& s = *m_state;
    const auto fail = [&s, error](const QString& why) {
        s.failed = true;
        if (error) *error = why;
        return false;
    };
    if (!isOpen()) return fail(QObject::tr("The archive isn't open"));
    const qint64 directoryOffset = s.out.pos();
    QByteArray directory;
    for (const Entry& entry : std::as_const(s.entries)) {
        // What doesn't fit 32 bits goes into the extra field, in this order.
        QByteArray extra;
        const bool wideSizes = entry.big || entry.size >= kMax32 || entry.packed >= kMax32;
        const bool wideOffset = entry.offset >= kMax32;
        if (wideSizes) {
            put64(&extra, quint64(entry.size));
            put64(&extra, quint64(entry.packed));
        }
        if (wideOffset) put64(&extra, quint64(entry.offset));
        const bool wide = !extra.isEmpty();
        put32(&directory, kCentralSignature);
        put16(&directory, quint16(wide ? 45 : 20));
        put16(&directory, quint16(wide ? 45 : 20));
        put16(&directory, kUtf8Names);
        put16(&directory, entry.method);
        put16(&directory, entry.time);
        put16(&directory, entry.date);
        put32(&directory, entry.crc);
        put32(&directory, wideSizes ? quint32(kMax32) : quint32(entry.packed));
        put32(&directory, wideSizes ? quint32(kMax32) : quint32(entry.size));
        put16(&directory, quint16(entry.name.size()));
        put16(&directory, quint16(wide ? extra.size() + 4 : 0));
        put16(&directory, 0);
        put16(&directory, 0);
        put16(&directory, 0);
        put32(&directory, 0);
        put32(&directory, wideOffset ? quint32(kMax32) : quint32(entry.offset));
        directory.append(entry.name);
        if (wide) {
            put16(&directory, kZip64Extra);
            put16(&directory, quint16(extra.size()));
            directory.append(extra);
        }
    }
    const qint64 count = s.entries.size();
    const qint64 directorySize = directory.size();
    QByteArray end;
    if (count >= kMax16 || directorySize >= kMax32 || directoryOffset >= kMax32) {
        put32(&end, kEnd64Signature);
        put64(&end, 44);
        put16(&end, 45);
        put16(&end, 45);
        put32(&end, 0);
        put32(&end, 0);
        put64(&end, quint64(count));
        put64(&end, quint64(count));
        put64(&end, quint64(directorySize));
        put64(&end, quint64(directoryOffset));
        put32(&end, kLocator64Signature);
        put32(&end, 0);
        put64(&end, quint64(directoryOffset + directorySize));
        put32(&end, 1);
    }
    put32(&end, kEndSignature);
    put16(&end, 0);
    put16(&end, 0);
    put16(&end, quint16(std::min(count, kMax16)));
    put16(&end, quint16(std::min(count, kMax16)));
    put32(&end, clamp32(directorySize));
    put32(&end, clamp32(directoryOffset));
    put16(&end, 0);
    if (!s.write(directory) || !s.write(end) || !s.out.flush()) {
        return fail(QObject::tr("Writing the archive failed: %1").arg(s.out.errorString()));
    }
    s.out.close();
    s.finished = true;
    return true;
}

namespace {

// The name of a file in an archive as a path below the folder it is unpacked into; empty
// when it would lead out of it.
QString safeEntryName(const QByteArray& raw) {
    QString name = QString::fromUtf8(raw);
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (name.isEmpty() || name.startsWith(QLatin1Char('/')) || name.contains(QLatin1Char(':'))) return {};
    const QStringList parts = name.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        if (part == QLatin1String("..") || part == QLatin1String(".")) return {};
    }
    return parts.join(QLatin1Char('/'));
}

// Writes the `packed` bytes of `in` from where it stands into `target`, inflated when
// `method` says so. Its checksum in `crc`, its size in `size`.
bool extract(QFile* in, quint16 method, qint64 packed, const QString& target, quint32* crc, qint64* size) {
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    QByteArray input(kChunk, Qt::Uninitialized);
    QByteArray output(kChunk, Qt::Uninitialized);
    uLong sum = crc32(0L, Z_NULL, 0);
    *size = 0;
    z_stream stream{};
    const bool inflating = method == kDeflated;
    if (inflating && inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
    struct End {
        z_stream* open;
        ~End() {
            if (open) inflateEnd(open);
        }
    } end{inflating ? &stream : nullptr};
    bool done = !inflating;
    qint64 left = packed;
    while (left > 0) {
        const qint64 count = in->read(input.data(), std::min<qint64>(left, input.size()));
        if (count <= 0) return false;
        left -= count;
        if (!inflating) {
            sum = crc32(sum, reinterpret_cast<const Bytef*>(input.constData()), uInt(count));
            if (out.write(input.constData(), count) != count) return false;
            *size += count;
            continue;
        }
        stream.next_in = reinterpret_cast<Bytef*>(input.data());
        stream.avail_in = uInt(count);
        while (stream.avail_in > 0 && !done) {
            stream.next_out = reinterpret_cast<Bytef*>(output.data());
            stream.avail_out = uInt(output.size());
            const int status = inflate(&stream, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END) return false;
            const qint64 made = output.size() - qint64(stream.avail_out);
            sum = crc32(sum, reinterpret_cast<const Bytef*>(output.constData()), uInt(made));
            if (made > 0 && out.write(output.constData(), made) != made) return false;
            *size += made;
            done = status == Z_STREAM_END;
        }
    }
    *crc = quint32(sum);
    return done && out.flush();
}

}  // namespace

bool unzip(const QString& archive, const QString& folder, QString* error) {
    const auto fail = [error](const QString& why) {
        if (error) *error = why;
        return false;
    };
    const QString shown = QDir::toNativeSeparators(archive);
    const QString broken = QObject::tr("%1 isn't a .zip usdcc can read").arg(shown);
    QFile in(archive);
    if (!in.open(QIODevice::ReadOnly)) return fail(QObject::tr("%1 can't be read: %2").arg(shown, in.errorString()));
    const qint64 total = in.size();

    // The end record: the last one in the file, behind at most a comment.
    const qint64 tailSize = std::min<qint64>(total, kEndSize + kMax16);
    if (tailSize < kEndSize || !in.seek(total - tailSize)) return fail(broken);
    const QByteArray tail = in.read(tailSize);
    qsizetype endAt = -1;
    for (qsizetype at = tail.size() - kEndSize; at >= 0; --at) {
        if (get32(tail, at) == kEndSignature) {
            endAt = at;
            break;
        }
    }
    if (endAt < 0) return fail(broken);
    qint64 count = get16(tail, endAt + 10);
    qint64 directorySize = get32(tail, endAt + 12);
    qint64 directoryOffset = get32(tail, endAt + 16);
    if (count == kMax16 || directorySize == kMax32 || directoryOffset == kMax32) {
        const qint64 locatorAt = total - tailSize + endAt - 20;
        if (locatorAt < 0 || !in.seek(locatorAt)) return fail(broken);
        const QByteArray locator = in.read(20);
        if (locator.size() != 20 || get32(locator, 0) != kLocator64Signature) return fail(broken);
        if (!in.seek(get64(locator, 8))) return fail(broken);
        const QByteArray end64 = in.read(56);
        if (end64.size() != 56 || get32(end64, 0) != kEnd64Signature) return fail(broken);
        count = get64(end64, 32);
        directorySize = get64(end64, 40);
        directoryOffset = get64(end64, 48);
    }
    if (directorySize < 0 || directoryOffset < 0 || directoryOffset + directorySize > total || directorySize > (qint64(1) << 30)) {
        return fail(broken);
    }
    if (!in.seek(directoryOffset)) return fail(broken);
    const QByteArray directory = in.read(directorySize);
    if (directory.size() != directorySize) return fail(broken);

    if (!QDir().mkpath(folder)) return fail(QObject::tr("Couldn't make %1").arg(QDir::toNativeSeparators(folder)));
    qsizetype at = 0;
    for (qint64 i = 0; i < count; ++i) {
        if (at + kCentralHeaderSize > directory.size() || get32(directory, at) != kCentralSignature) return fail(broken);
        const quint16 flags = get16(directory, at + 8);
        const quint16 method = get16(directory, at + 10);
        const quint32 crc = get32(directory, at + 16);
        qint64 packed = get32(directory, at + 20);
        qint64 size = get32(directory, at + 24);
        const qsizetype nameSize = get16(directory, at + 28);
        const qsizetype extraSize = get16(directory, at + 30);
        const qsizetype commentSize = get16(directory, at + 32);
        qint64 offset = get32(directory, at + 42);
        const qsizetype next = at + kCentralHeaderSize + nameSize + extraSize + commentSize;
        if (next > directory.size()) return fail(broken);
        const QByteArray rawName = directory.mid(at + kCentralHeaderSize, nameSize);
        // The 64-bit values of those that are all ones, in this order.
        qsizetype extraAt = at + kCentralHeaderSize + nameSize;
        const qsizetype extraEnd = extraAt + extraSize;
        while (extraAt + 4 <= extraEnd) {
            const quint16 id = get16(directory, extraAt);
            const qsizetype fieldSize = get16(directory, extraAt + 2);
            qsizetype field = extraAt + 4;
            extraAt = field + fieldSize;
            if (id != kZip64Extra || extraAt > extraEnd) continue;
            for (qint64* value : {&size, &packed, &offset}) {
                if (*value != kMax32 || field + 8 > extraAt) continue;
                *value = get64(directory, field);
                field += 8;
            }
        }
        at = next;

        const bool isFolder = rawName.endsWith('/');
        const QString name = safeEntryName(rawName);
        if (name.isEmpty()) {
            return fail(QObject::tr("%1 holds a file that would be written outside the folder: %2").arg(shown, QString::fromUtf8(rawName)));
        }
        const QString target = folder + QLatin1Char('/') + name;
        if (isFolder) {
            if (!QDir().mkpath(target)) return fail(QObject::tr("Couldn't make %1").arg(QDir::toNativeSeparators(target)));
            continue;
        }
        if (flags & kEncrypted) return fail(QObject::tr("%1 is encrypted").arg(shown));
        if (method != kStored && method != kDeflated) {
            return fail(QObject::tr("%1 in %2 is compressed in a way usdcc can't read").arg(name, shown));
        }
        if (offset < 0 || packed < 0 || !in.seek(offset)) return fail(broken);
        const QByteArray local = in.read(kLocalHeaderSize);
        if (local.size() != kLocalHeaderSize || get32(local, 0) != kLocalSignature) return fail(broken);
        const qint64 dataAt = offset + kLocalHeaderSize + get16(local, 26) + get16(local, 28);
        if (dataAt + packed > total || !in.seek(dataAt)) return fail(broken);
        if (!QDir().mkpath(QFileInfo(target).path())) {
            return fail(QObject::tr("Couldn't make the folder of %1").arg(QDir::toNativeSeparators(target)));
        }
        quint32 foundCrc = 0;
        qint64 foundSize = 0;
        if (!extract(&in, method, packed, target, &foundCrc, &foundSize)) {
            return fail(QObject::tr("%1 couldn't be unpacked from %2").arg(name, shown));
        }
        if (foundCrc != crc || foundSize != size) return fail(QObject::tr("%1 in %2 is damaged").arg(name, shown));
    }
    return true;
}

}  // namespace usdcc::usd
