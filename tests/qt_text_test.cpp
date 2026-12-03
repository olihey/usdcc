// usdcc/core/qt_text.h: the text, path and size conversions every Qt file shares
// (docs/CODE_ASSESSMENT.md §2.3).
#include "test_harness.h"

#include "usdcc/core/qt_text.h"

#include <QLatin1String>

#include <filesystem>
#include <string>

using usdcc::core::byteSizeText;
using usdcc::core::qs;
using usdcc::core::toPath;
using usdcc::core::toQString;

namespace {
USDCC_DECLARE_TR_FUNCTION("qt_text_test")
}

USDCC_TEST(qt_text_utf8) {
    CHECK(qs(std::string("caf\xc3\xa9")) == QString::fromUtf16(u"caf\u00e9"), "UTF-8 in, the same characters out");
    CHECK(tr("Delete %n Prims", nullptr, 3) == QLatin1String("Delete 3 Prims"), "tr() with no translation fills in the count");
}

USDCC_TEST(qt_text_paths) {
    const std::filesystem::path path = std::filesystem::path(u"folder") / u"\u00e9t\u00e9.usda";
    CHECK(toQString(path) == QString::fromUtf16(u"folder/\u00e9t\u00e9.usda"), "'/' between parts, any character kept");
    CHECK(toPath(toQString(path)) == path, "and back");
    CHECK(toQString(std::filesystem::path("a/../b")) == QLatin1String("a/../b"), "not cleaned");
#ifdef _WIN32
    CHECK(toQString(std::filesystem::path(L"C:\\stages\\a.usd")) == QLatin1String("C:/stages/a.usd"), "'/' on Windows too");
#endif
}

USDCC_TEST(qt_text_sizes) {
    CHECK(byteSizeText(0) == QLatin1String("0 KB"), "nothing");
    CHECK(byteSizeText(10) == QLatin1String("1 KB") && byteSizeText(1452) == QLatin1String("1 KB"), "a little is never nothing");
    CHECK(byteSizeText(12 * 1024) == QLatin1String("12 KB"), "kilobytes");
    CHECK(byteSizeText(1677721) == QLatin1String("1.6 MB"), "below 10 MB, one decimal");
    CHECK(byteSizeText(224395264) == QLatin1String("214 MB"), "from 10 MB, none");
    CHECK(byteSizeText(qint64(1717986918)) == QLatin1String("1.6 GB"), "gigabytes");
}
