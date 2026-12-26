#include "usdcc/usd/usda_completion.h"
#include "usdcc/core/qt_text.h"

#include <pxr/base/tf/type.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/kind/registry.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/primDefinition.h>
#include <pxr/usd/usd/schemaBase.h>
#include <pxr/usd/usd/schemaRegistry.h>

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <climits>
#include <map>
#include <memory>
#include <mutex>
#include <set>

namespace usdcc::usd::usda {

namespace {

// --- What USD knows, read once -------------------------------------------------------------

using usdcc::core::qs;

struct Registry {
    std::vector<CompletionItem> primTypes;   // concrete typed schemas
    std::vector<CompletionItem> typedTypes;  // every typed schema, abstract ones too
    std::vector<CompletionItem> apis;        // applied API schemas; a multiple-apply one with ':'
    std::vector<CompletionItem> valueTypes;  // float3, token[], ...
    std::set<QString> valueTypeNames;
    std::vector<CompletionItem> layerKeys, primKeys, propertyKeys;
    std::vector<CompletionItem> kinds;
};

std::vector<CompletionItem> metadataKeys(PXR_NS::SdfSpecType type, std::initializer_list<const char*> extra) {
    // Sdf's field names where the text format spells them otherwise; some aren't written as keys.
    static const std::map<std::string, std::string> spelled = {{"documentation", "doc"},
                                                               {"variantSelection", "variants"},
                                                               {"variantSetNames", "variantSets"},
                                                               {"inheritPaths", "inherits"},
                                                               {"subLayerOffsets", ""},
                                                               {"comment", ""},
                                                               {"typeName", ""},
                                                               {"specifier", ""}};
    std::set<QString> names;
    for (const PXR_NS::TfToken& field : PXR_NS::SdfSchema::GetInstance().GetMetadataFields(type)) {
        std::string name = field.GetString();
        if (const auto found = spelled.find(name); found != spelled.end()) name = found->second;
        if (!name.empty()) names.insert(qs(name));
    }
    for (const char* name : extra) names.insert(QString::fromLatin1(name));
    std::vector<CompletionItem> items;
    for (const QString& name : names) items.push_back({name, QStringLiteral("metadata"), {}});
    return items;
}

const Registry& registry() {
    static std::once_flag once;
    static Registry made;
    std::call_once(once, []() {
        PXR_NS::UsdSchemaRegistry::GetInstance();  // loads the plugins' schemas first
        std::set<PXR_NS::TfType> types;
        PXR_NS::TfType::Find<PXR_NS::UsdSchemaBase>().GetAllDerivedTypes(&types);
        for (const PXR_NS::TfType& type : types) {
            const QString name = qs(PXR_NS::UsdSchemaRegistry::GetSchemaTypeName(type).GetString());
            if (name.isEmpty()) continue;
            if (PXR_NS::UsdSchemaRegistry::IsTyped(type)) {
                const bool concrete = PXR_NS::UsdSchemaRegistry::IsConcrete(type);
                made.typedTypes.push_back({name, QStringLiteral("prim type"), concrete ? QString() : QStringLiteral("abstract")});
                if (concrete) made.primTypes.push_back({name, QStringLiteral("prim type"), qs(type.GetTypeName())});
            } else if (PXR_NS::UsdSchemaRegistry::IsAppliedAPISchema(type)) {
                const bool multiple = PXR_NS::UsdSchemaRegistry::IsMultipleApplyAPISchema(type);
                made.apis.push_back({multiple ? name + u':' : name, QStringLiteral("api"),
                                     multiple ? QStringLiteral("multiple-apply: an instance name after the colon")
                                              : QStringLiteral("single-apply")});
            }
        }
        const auto byText = [](const CompletionItem& a, const CompletionItem& b) { return a.text < b.text; };
        std::sort(made.primTypes.begin(), made.primTypes.end(), byText);
        std::sort(made.typedTypes.begin(), made.typedTypes.end(), byText);
        std::sort(made.apis.begin(), made.apis.end(), byText);
        for (const PXR_NS::SdfValueTypeName& type : PXR_NS::SdfSchema::GetInstance().GetAllTypes()) {
            made.valueTypeNames.insert(qs(type.GetAsToken().GetString()));
            if (type.GetArrayType()) made.valueTypeNames.insert(qs(type.GetArrayType().GetAsToken().GetString()));
        }
        for (const QString& name : made.valueTypeNames) made.valueTypes.push_back({name, QStringLiteral("type"), {}});
        made.layerKeys = metadataKeys(PXR_NS::SdfSpecTypePseudoRoot, {"subLayers", "doc", "defaultPrim", "customLayerData"});
        made.primKeys = metadataKeys(PXR_NS::SdfSpecTypePrim, {"apiSchemas", "kind", "active", "instanceable", "hidden", "doc",
                                                               "customData", "assetInfo", "references", "payload", "inherits",
                                                               "specializes", "variantSets", "variants"});
        std::vector<CompletionItem> attribute = metadataKeys(PXR_NS::SdfSpecTypeAttribute,
                                                             {"doc", "customData", "displayName", "displayGroup", "hidden",
                                                              "interpolation", "elementSize", "allowedTokens", "colorSpace"});
        std::set<QString> seen;
        for (const CompletionItem& item : attribute) seen.insert(item.text);
        for (const CompletionItem& item : metadataKeys(PXR_NS::SdfSpecTypeRelationship, {})) {
            if (seen.insert(item.text).second) attribute.push_back(item);
        }
        std::sort(attribute.begin(), attribute.end(), byText);
        made.propertyKeys = std::move(attribute);
        for (const PXR_NS::TfToken& kind : PXR_NS::KindRegistry::GetAllKinds()) {
            made.kinds.push_back({qs(kind.GetString()), QStringLiteral("kind"), {}});
        }
        std::sort(made.kinds.begin(), made.kinds.end(), byText);
    });
    return made;
}

// The properties a prim of `type` with `apis` applied has, from its prim definition. Kept for
// each pair asked, so typing doesn't build the definition again.
struct PropertyInfo {
    QString name;
    QString typeName;  // "rel" for a relationship
    QString detail;
    QStringList allowedTokens;
};

const std::vector<PropertyInfo>& propertiesOf(const QString& type, const QStringList& apis) {
    static std::mutex mutex;
    static std::map<QString, std::vector<PropertyInfo>> cache;
    const QString key = type + u'|' + apis.join(u',');
    std::lock_guard lock(mutex);
    if (const auto found = cache.find(key); found != cache.end()) return found->second;
    std::vector<PropertyInfo>& properties = cache[key];
    const PXR_NS::UsdSchemaRegistry& schemas = PXR_NS::UsdSchemaRegistry::GetInstance();
    PXR_NS::TfTokenVector applied;
    for (const QString& api : apis) applied.emplace_back(api.toStdString());
    std::unique_ptr<PXR_NS::UsdPrimDefinition> composed;
    const PXR_NS::UsdPrimDefinition* definition = nullptr;
    if (applied.empty()) {
        definition = schemas.FindConcretePrimDefinition(PXR_NS::TfToken(type.toStdString()));
    } else {
        composed = schemas.BuildComposedPrimDefinition(PXR_NS::TfToken(type.toStdString()), applied);
        definition = composed.get();
    }
    if (!definition) return properties;
    for (const PXR_NS::TfToken& name : definition->GetPropertyNames()) {
        const PXR_NS::UsdPrimDefinition::Property property = definition->GetPropertyDefinition(name);
        if (!property) continue;
        PropertyInfo info;
        info.name = qs(name.GetString());
        if (property.IsRelationship()) {
            info.typeName = QStringLiteral("rel");
        } else if (const PXR_NS::UsdPrimDefinition::Attribute attribute = definition->GetAttributeDefinition(name)) {
            info.typeName = qs(attribute.GetTypeName().GetAsToken().GetString());
            PXR_NS::VtTokenArray tokens;
            if (attribute.GetMetadata(PXR_NS::SdfFieldKeys->AllowedTokens, &tokens)) {
                for (const PXR_NS::TfToken& token : tokens) info.allowedTokens.append(qs(token.GetString()));
            }
        }
        QString doc = qs(property.GetDocumentation()).trimmed();
        if (doc.size() > 300) doc = doc.left(300) + QStringLiteral("...");
        info.detail = (property.GetVariability() == PXR_NS::SdfVariabilityUniform ? QStringLiteral("uniform ") : QString()) +
                      info.typeName + u' ' + info.name + (doc.isEmpty() ? QString() : QStringLiteral("\n\n") + doc);
        properties.push_back(std::move(info));
    }
    return properties;
}

// usdGenSchema's customData keys (docs/done/SCHEMAS.md): on a class, on the GLOBAL class, and on a
// property.
struct GenSchemaKey {
    const char* type;
    const char* name;
    const char* detail;
};
constexpr GenSchemaKey kGenSchemaKeys[] = {
    {"string", "className", "The C++ class name, when it isn't the schema's name"},
    {"token", "apiSchemaType", "singleApply, multipleApply or nonApplied"},
    {"token[]", "apiSchemaCanOnlyApplyTo", "The prim types an API can apply to"},
    {"token[]", "apiSchemaAutoApplyTo", "The prim types an API applies itself to"},
    {"token[]", "apiSchemaAllowedInstanceNames", "A multiple-apply API's allowed instance names"},
    {"token", "propertyNamespacePrefix", "A multiple-apply API's property namespace"},
    {"string", "extraIncludes", "C++ includes for the generated header"},
    {"bool", "isUsdShadeContainer", "Its prims hold shading networks"},
    {"bool", "providesUsdShadeConnectableAPIBehavior", "It has UsdShade connectable behaviour"},
    {"string", "libraryName", "GLOBAL: the library's name"},
    {"string", "libraryPath", "GLOBAL: the library's include path"},
    {"string", "libraryPrefix", "GLOBAL: the prefix of its classes"},
    {"string", "tokensPrefix", "GLOBAL: the prefix of its tokens"},
    {"bool", "useLiteralIdentifier", "GLOBAL: names as written, not camel-cased"},
    {"bool", "skipCodeGeneration", "GLOBAL: codeless, no C++ (usdcc's libraries are)"},
    {"string", "apiName", "A property's name in the C++ API"},
};

// --- The text before the cursor ------------------------------------------------------------

enum class Tok {
    Ident,
    String,
    Asset,
    Path,
    Number,
    Punct
};
struct Lexeme {
    Tok kind;
    QString text;
};

enum class Frame {
    Layer,
    LayerMeta,
    PrimMeta,
    PropertyMeta,
    PrimBody,
    VariantSetBody,
    Dictionary,
    List,
    Other
};

struct Scope {
    Frame kind = Frame::Layer;
    std::vector<Lexeme> statement;  // since the line (or ;) began
    QString primType;              // PrimMeta, PrimBody
    QStringList apis;              // PrimMeta: read so far; PrimBody: the prim's
    QString key;                   // List, Dictionary: the name before its =
    bool customData = false;       // a Dictionary in customData
    QStringList pendingApis;       // a closed PrimMeta's, for the body after it
};

// Where the cursor ends up: in code, or inside something not closed yet.
enum class End {
    Code,
    String,
    Path,
    Asset,
    Comment,
    LongString
};

bool isSpecifier(const QString& word) {
    return word == QLatin1String("def") || word == QLatin1String("over") || word == QLatin1String("class");
}

bool isHeader(const std::vector<Lexeme>& statement) {
    return !statement.empty() && statement.front().kind == Tok::Ident && isSpecifier(statement.front().text);
}

QString headerType(const std::vector<Lexeme>& statement) {
    return statement.size() >= 2 && statement[1].kind == Tok::Ident ? statement[1].text : QString();
}

bool isIdentStart(QChar c) { return c.isLetter() || c == u'_'; }
bool isIdentChar(QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u':' || c == u'.'; }

// The name before the last = of a statement ("apiSchemas" in prepend apiSchemas = [).
QString keyBeforeEquals(const std::vector<Lexeme>& statement) {
    for (int i = int(statement.size()) - 1; i > 0; --i) {
        if (statement[i].kind == Tok::Punct && statement[i].text == QLatin1String("=")) {
            return statement[i - 1].kind == Tok::Ident ? statement[i - 1].text : QString();
        }
    }
    return {};
}

QString unquoted(const QString& text) {
    QString out = text;
    while (!out.isEmpty() && (out.front() == u'"' || out.front() == u'\'')) out.remove(0, 1);
    while (!out.isEmpty() && (out.back() == u'"' || out.back() == u'\'')) out.chop(1);
    return out;
}

class Scanner {
public:
    Scanner() { m_stack.push_back({}); }

    // A line, to `limit` characters: the last line stops at what the cursor completes.
    void scan(const QString& line, int limit, bool last) {
        const int n = std::min<int>(limit, line.size());
        int i = 0;
        if (m_triple != 0) {
            const QString close(3, QChar(m_triple));
            const int at = line.indexOf(close, 0);
            if (at < 0 || at + 3 > n) {
                if (last) m_end = End::LongString;
                return;
            }
            m_triple = 0;
            push({Tok::String, QStringLiteral("\"\"\"")});
            i = at + 3;
        }
        while (i < n) {
            const QChar c = line[i];
            if (c == u' ' || c == u'\t' || c == u'\r') {
                ++i;
                continue;
            }
            if (c == u'#') {
                if (last) m_end = End::Comment;
                return;
            }
            if (c == u'"' || c == u'\'') {
                if (line.mid(i, 3) == QString(3, c)) {
                    const int at = line.indexOf(QString(3, c), i + 3);
                    if (at < 0 || at + 3 > n) {
                        m_triple = c.unicode();
                        if (last) m_end = End::LongString;
                        return;
                    }
                    push({Tok::String, line.mid(i, at + 3 - i)});
                    i = at + 3;
                    continue;
                }
                int j = i + 1;
                while (j < n && line[j] != c) j += line[j] == u'\\' ? 2 : 1;
                if (j >= n) {
                    if (last) {  // the cursor's in it: what's before it is the statement
                        m_end = End::String;
                        m_start = i + 1;
                        return;
                    }
                    push({Tok::String, line.mid(i, n - i)});
                    return;
                }
                push({Tok::String, line.mid(i, j + 1 - i)});
                i = j + 1;
                continue;
            }
            if (c == u'@') {
                const bool triple = line.mid(i, 3) == QLatin1String("@@@");
                const int open = triple ? 3 : 1;
                const int at = line.indexOf(triple ? QStringLiteral("@@@") : QStringLiteral("@"), i + open);
                if (at < 0 || at + open > n) {
                    if (last) {
                        m_end = End::Asset;
                        m_start = i + open;
                    }
                    return;
                }
                push({Tok::Asset, line.mid(i, at + open - i)});
                i = at + open;
                continue;
            }
            if (c == u'<') {
                const int at = line.indexOf(u'>', i + 1);
                if (at < 0 || at >= n) {
                    if (last) {
                        m_end = End::Path;
                        m_start = i + 1;
                    }
                    return;
                }
                push({Tok::Path, line.mid(i, at + 1 - i)});
                i = at + 1;
                continue;
            }
            if (isIdentStart(c)) {
                int j = i + 1;
                while (j < n && isIdentChar(line[j])) ++j;
                if (j + 2 <= n && line.mid(j, 2) == QLatin1String("[]")) j += 2;  // float3[]
                push({Tok::Ident, line.mid(i, j - i)});
                i = j;
                continue;
            }
            if (c.isDigit() || ((c == u'-' || c == u'+' || c == u'.') && i + 1 < n && line[i + 1].isDigit())) {
                int j = i + 1;
                while (j < n && (line[j].isLetterOrNumber() || line[j] == u'.' || line[j] == u'-' || line[j] == u'+')) ++j;
                push({Tok::Number, line.mid(i, j - i)});
                i = j;
                continue;
            }
            punct(c);
            ++i;
        }
    }

    void newline() {
        Scope& top = m_stack.back();
        // A prim's header goes on to its ( or { on a later line.
        if (!isHeader(top.statement)) top.statement.clear();
    }

    const std::vector<Scope>& stack() const { return m_stack; }
    End end() const { return m_end; }
    int start() const { return m_start; }
    // The prim around the cursor, for a variant's body.
    const Scope* enclosingPrim() const {
        for (auto it = m_stack.rbegin(); it != m_stack.rend(); ++it) {
            if (it->kind == Frame::PrimBody) return &*it;
        }
        return nullptr;
    }

private:
    void push(Lexeme token) {
        Scope& top = m_stack.back();
        // The prim's applied APIs, from its metadata.
        if (token.kind == Tok::String && top.kind == Frame::List && top.key == QLatin1String("apiSchemas") &&
            m_stack.size() >= 2 && m_stack[m_stack.size() - 2].kind == Frame::PrimMeta) {
            m_stack[m_stack.size() - 2].apis.append(unquoted(token.text));
        }
        top.statement.push_back(std::move(token));
    }

    void open(Scope scope) { m_stack.push_back(std::move(scope)); }

    void punct(QChar c) {
        Scope& top = m_stack.back();
        if (c == u'(') {
            Scope scope;
            if (top.kind == Frame::Layer && !m_seenPrim && top.statement.empty()) {
                scope.kind = Frame::LayerMeta;
            } else if (isHeader(top.statement)) {
                scope.kind = Frame::PrimMeta;
                scope.primType = headerType(top.statement);
            } else if ((top.kind == Frame::PrimBody || top.kind == Frame::Layer) && top.statement.size() >= 2 &&
                       top.statement.front().kind == Tok::Ident && top.statement[1].kind == Tok::Ident) {
                scope.kind = Frame::PropertyMeta;
            } else {
                scope.kind = Frame::Other;  // a tuple
            }
            top.statement.push_back({Tok::Punct, QString(c)});
            open(std::move(scope));
            return;
        }
        if (c == u'{') {
            Scope scope;
            if (isHeader(top.statement)) {
                scope.kind = Frame::PrimBody;
                scope.primType = headerType(top.statement);
                scope.apis = top.pendingApis;
                top.pendingApis.clear();
                top.statement.clear();
                m_seenPrim = true;
            } else if (top.kind == Frame::VariantSetBody) {
                // A variant: more of the prim it's in.
                scope.kind = Frame::PrimBody;
                if (const Scope* prim = enclosingPrim()) {
                    scope.primType = prim->primType;
                    scope.apis = prim->apis;
                }
                top.statement.clear();
            } else if (!top.statement.empty() && top.statement.front().kind == Tok::Ident &&
                       top.statement.front().text == QLatin1String("variantSet")) {
                scope.kind = Frame::VariantSetBody;
                top.statement.clear();
            } else if (!top.statement.empty() && top.statement.back().text == QLatin1String("=")) {
                const QString key = keyBeforeEquals(top.statement);
                if (key.endsWith(QLatin1String(".timeSamples")) || key.endsWith(QLatin1String(".spline"))) {
                    scope.kind = Frame::Other;
                } else {
                    scope.kind = Frame::Dictionary;
                    scope.key = key;
                    scope.customData = top.customData || key == QLatin1String("customData");
                }
                top.statement.push_back({Tok::Punct, QString(c)});
            } else {
                scope.kind = Frame::Other;
                top.statement.push_back({Tok::Punct, QString(c)});
            }
            open(std::move(scope));
            return;
        }
        if (c == u'[') {
            Scope scope;
            scope.kind = Frame::List;
            scope.key = keyBeforeEquals(top.statement);
            if (scope.key.isEmpty() && top.kind == Frame::List) scope.key = top.key;
            scope.customData = top.customData;
            top.statement.push_back({Tok::Punct, QString(c)});
            open(std::move(scope));
            return;
        }
        if (c == u')' || c == u']' || c == u'}') {
            if (m_stack.size() <= 1) return;
            const Scope closed = std::move(m_stack.back());
            m_stack.pop_back();
            Scope& parent = m_stack.back();
            if (closed.kind == Frame::PrimMeta) parent.pendingApis = closed.apis;
            if (closed.kind == Frame::PrimBody) parent.statement.clear();
            return;
        }
        if (c == u';') {
            top.statement.clear();
            return;
        }
        top.statement.push_back({Tok::Punct, QString(c)});
    }

    std::vector<Scope> m_stack;
    ushort m_triple = 0;  // inside a """ or ''' string: its quote
    bool m_seenPrim = false;
    End m_end = End::Code;
    int m_start = 0;
};

// Where scanning starts: a line at the top level (a root prim's header, written at column 0),
// so a big text isn't read from the start for every keystroke. 20,000 lines back at most.
int scanStart(const CompletionSource& source, int line) {
    constexpr int kMaxBack = 20000;
    const int floor = std::max(0, line - kMaxBack);
    if (floor == 0 && line < 2000) return 0;  // short: from the start, the layer's metadata too
    for (int i = line - 1; i > floor; --i) {
        const QString text = source.line(i);
        if (!(text.startsWith(QLatin1String("def ")) || text.startsWith(QLatin1String("over ")) ||
              text.startsWith(QLatin1String("class "))))
            continue;
        if (source.lineState && source.lineState(i) != Outside) continue;
        return i;
    }
    return floor;
}

void addAll(std::vector<CompletionItem>* items, const std::vector<CompletionItem>& more) {
    items->insert(items->end(), more.begin(), more.end());
}

void addWords(std::vector<CompletionItem>* items, std::initializer_list<const char*> words, const QString& kind) {
    for (const char* word : words) items->push_back({QString::fromLatin1(word), kind, {}});
}

bool isQualifier(const QString& word) {
    static const std::set<QString> qualifiers = {QStringLiteral("custom"), QStringLiteral("uniform"),
                                                 QStringLiteral("varying"), QStringLiteral("prepend"),
                                                 QStringLiteral("append"), QStringLiteral("delete"),
                                                 QStringLiteral("add"), QStringLiteral("reorder")};
    return qualifiers.count(word) > 0;
}

bool isListOp(const QString& word) {
    return word == QLatin1String("prepend") || word == QLatin1String("append") || word == QLatin1String("delete") ||
           word == QLatin1String("add") || word == QLatin1String("reorder");
}

// The tokens of a statement without its leading qualifiers (custom, uniform, prepend, ...).
std::vector<Lexeme> withoutQualifiers(const std::vector<Lexeme>& statement, bool* hadUniform = nullptr) {
    std::size_t i = 0;
    while (i < statement.size() && statement[i].kind == Tok::Ident && isQualifier(statement[i].text)) {
        if (hadUniform && statement[i].text == QLatin1String("uniform")) *hadUniform = true;
        ++i;
    }
    return {statement.begin() + std::ptrdiff_t(i), statement.end()};
}

}  // namespace

CompletionResult completions(const CompletionSource& source, int line, int column, bool explicitly) {
    CompletionResult result;
    if (!source.line || line < 0 || line >= source.lineCount) return result;
    const QString current = source.line(line);
    column = std::clamp(column, 0, int(current.size()));

    // The name being typed, which the items replace.
    int wordStart = column;
    while (wordStart > 0 && isIdentChar(current[wordStart - 1])) --wordStart;
    const QString word = current.mid(wordStart, column - wordStart);

    Scanner scanner;
    for (int i = scanStart(source, line); i < line; ++i) {
        scanner.scan(source.line(i), INT_MAX, false);
        scanner.newline();
    }
    scanner.scan(current, wordStart, true);
    const Registry& known = registry();
    const Scope& top = scanner.stack().back();
    const std::vector<Lexeme>& statement = top.statement;
    const Scope* prim = scanner.enclosingPrim();

    switch (scanner.end()) {
        case End::Comment:
        case End::LongString: return result;
        case End::Path: {
            result.start = scanner.start();
            if (source.primPaths) {
                for (const std::string& path : source.primPaths()) result.items.push_back({qs(path), QStringLiteral("path"), {}});
            }
            return result;
        }
        case End::Asset: {
            result.start = scanner.start();
            if (source.assetDirectory.isEmpty()) return result;
            const QString typed = current.mid(result.start, column - result.start);
            const int slash = typed.lastIndexOf(u'/');
            const QString folder = slash < 0 ? QString() : typed.left(slash + 1);
            const QDir dir(QDir(source.assetDirectory).filePath(folder.isEmpty() ? QStringLiteral(".") : folder));
            for (const QFileInfo& entry : dir.entryInfoList(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name)) {
                result.items.push_back({folder + entry.fileName() + (entry.isDir() ? QStringLiteral("/") : QString()),
                                        entry.isDir() ? QStringLiteral("folder") : QStringLiteral("file"),
                                        {}});
            }
            return result;
        }
        case End::String: {
            result.start = scanner.start();
            // In apiSchemas = ["...: the applied API schemas.
            if (top.kind == Frame::List && top.key == QLatin1String("apiSchemas")) {
                addAll(&result.items, known.apis);
                return result;
            }
            if (source.schemaFile && top.kind == Frame::List &&
                (top.key == QLatin1String("apiSchemaCanOnlyApplyTo") || top.key == QLatin1String("apiSchemaAutoApplyTo"))) {
                addAll(&result.items, known.typedTypes);
                return result;
            }
            const QString key = keyBeforeEquals(statement);
            if (statement.empty() || statement.back().text != QLatin1String("=")) return result;
            if (top.kind == Frame::PrimMeta && key == QLatin1String("kind")) {
                addAll(&result.items, known.kinds);
                return result;
            }
            if (source.schemaFile && top.kind == Frame::Dictionary && key == QLatin1String("apiSchemaType")) {
                addWords(&result.items, {"singleApply", "multipleApply", "nonApplied"}, QStringLiteral("token"));
                return result;
            }
            // A token attribute's value: its allowed tokens.
            if (top.kind == Frame::PrimBody && prim) {
                const std::vector<Lexeme> rest = withoutQualifiers(statement);
                if (rest.size() == 3 && rest[0].text == QLatin1String("token")) {
                    for (const PropertyInfo& property : propertiesOf(prim->primType, prim->apis)) {
                        if (property.name != rest[1].text) continue;
                        for (const QString& token : property.allowedTokens) {
                            result.items.push_back({token, QStringLiteral("token"), {}});
                        }
                    }
                }
            }
            return result;
        }
        case End::Code: break;
    }

    // A name: two characters typed first, unless asked.
    if (!explicitly && word.size() < 2) return result;
    result.start = wordStart;
    std::vector<CompletionItem>& items = result.items;
    const auto firstIs = [&statement](const char* firstWord) {
        return !statement.empty() && statement.front().kind == Tok::Ident && statement.front().text == QLatin1String(firstWord);
    };

    switch (top.kind) {
        case Frame::Layer:
            if (statement.empty())
                addWords(&items, {"def", "over", "class"}, QStringLiteral("keyword"));
            else if (statement.size() == 1 && isHeader(statement))
                addAll(&items, known.primTypes);
            break;
        case Frame::PrimBody: {
            if (statement.empty()) {
                addWords(&items, {"def", "over", "class", "variantSet", "custom", "uniform", "rel"}, QStringLiteral("keyword"));
                addAll(&items, known.valueTypes);
                break;
            }
            if (statement.size() == 1 && isHeader(statement)) {
                addAll(&items, known.primTypes);
                break;
            }
            if (isHeader(statement) || firstIs("variantSet")) break;
            bool uniform = false;
            const std::vector<Lexeme> rest = withoutQualifiers(statement, &uniform);
            if (rest.empty()) {
                // custom, uniform, prepend ...: a type next.
                if (!uniform) addWords(&items, {"uniform"}, QStringLiteral("keyword"));
                addWords(&items, {"rel"}, QStringLiteral("keyword"));
                addAll(&items, known.valueTypes);
                break;
            }
            if (rest.size() == 1 && rest[0].kind == Tok::Ident &&
                (rest[0].text == QLatin1String("rel") || known.valueTypeNames.count(rest[0].text))) {
                // The prim's properties of that type: the schema's and its applied APIs'.
                if (!prim) break;
                for (const PropertyInfo& property : propertiesOf(prim->primType, prim->apis)) {
                    if (property.typeName != rest[0].text) continue;
                    items.push_back({property.name, rest[0].text == QLatin1String("rel") ? QStringLiteral("relationship") : QStringLiteral("attribute"),
                                     property.detail});
                }
            }
            break;
        }
        case Frame::LayerMeta:
        case Frame::PrimMeta:
        case Frame::PropertyMeta: {
            const std::vector<CompletionItem>& keys = top.kind == Frame::LayerMeta  ? known.layerKeys
                                                      : top.kind == Frame::PrimMeta ? known.primKeys
                                                                                    : known.propertyKeys;
            if (statement.empty()) {
                if (top.kind != Frame::LayerMeta) addWords(&items, {"prepend", "append", "delete", "add", "reorder"}, QStringLiteral("keyword"));
                addAll(&items, keys);
            } else if (statement.size() == 1 && statement[0].kind == Tok::Ident && isListOp(statement[0].text)) {
                addAll(&items, keys);
            } else if (!statement.empty() && statement.back().text == QLatin1String("=")) {
                const QString key = keyBeforeEquals(statement);
                if (key == QLatin1String("active") || key == QLatin1String("instanceable") || key == QLatin1String("hidden")) {
                    addWords(&items, {"true", "false"}, QStringLiteral("value"));
                }
            }
            break;
        }
        case Frame::Dictionary: {
            const bool genSchema = source.schemaFile && top.customData;
            if (statement.empty()) {
                if (genSchema) {
                    for (const GenSchemaKey& key : kGenSchemaKeys) {
                        items.push_back({QString::fromLatin1(key.type) + u' ' + QString::fromLatin1(key.name),
                                         QStringLiteral("usdGenSchema"), QString::fromLatin1(key.detail)});
                    }
                }
                addWords(&items, {"dictionary"}, QStringLiteral("keyword"));
                addAll(&items, known.valueTypes);
            } else if (genSchema && statement.size() == 1 && statement[0].kind == Tok::Ident) {
                for (const GenSchemaKey& key : kGenSchemaKeys) {
                    if (statement[0].text != QLatin1String(key.type)) continue;
                    items.push_back({QString::fromLatin1(key.name), QStringLiteral("usdGenSchema"), QString::fromLatin1(key.detail)});
                }
            }
            break;
        }
        case Frame::List:
            if (top.key == QLatin1String("apiSchemas")) {
                for (const CompletionItem& api : known.apis) items.push_back({u'"' + api.text + (api.text.endsWith(u':') ? QString() : QStringLiteral("\"")), api.kind, api.detail});
            }
            break;
        case Frame::VariantSetBody:
        case Frame::Other: break;
    }
    return result;
}

}  // namespace usdcc::usd::usda
