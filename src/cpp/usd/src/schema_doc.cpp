#include "usdcc/usd/schema_doc.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <vector>

namespace usdcc::usd {

namespace {

std::string trimmed(const std::string& text) {
    const auto begin = text.find_first_not_of(" \t\r");
    if (begin == std::string::npos) return {};
    return text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return text;
}

std::string escaped(const std::string& text) {
    std::string html;
    for (const char c : text) {
        switch (c) {
            case '&': html += "&amp;"; break;
            case '<': html += "&lt;"; break;
            case '>': html += "&gt;"; break;
            default: html += c;
        }
    }
    return html;
}

// Text escaped, but for the HTML tags the docs use for emphasis and lists,
// which are kept without their attributes. Layout tags (<center>, <p>, <a>) go.
std::string escapedKeepingTags(const std::string& text) {
    static const std::set<std::string> kept{"b", "i", "em", "strong", "code", "tt", "sub", "sup", "u", "ul", "ol", "li", "br"};
    static const std::set<std::string> dropped{"center", "p", "a", "span", "div", "img", "font"};
    static const std::regex tag(R"(^<(/?)([A-Za-z][A-Za-z0-9]*)\b[^<>]*>)");
    std::string html;
    for (std::size_t i = 0; i < text.size();) {
        std::smatch match;
        if (text[i] == '<') {
            const std::string rest = text.substr(i);
            if (std::regex_search(rest, match, tag)) {
                const std::string name = lower(match[2].str());
                if (kept.count(name) || dropped.count(name)) {
                    if (kept.count(name)) html += name == "br" ? std::string("<br>") : "<" + match[1].str() + name + ">";
                    i += std::size_t(match.length(0));
                    continue;
                }
            }
        }
        html += escaped(std::string(1, text[i]));
        ++i;
    }
    return html;
}

// What follows a command: "word" up to the punctuation that ends a sentence.
const std::string kWord = R"re(([^\s<>,;!?"]+?)(?=[.,;:!?)\]]*(?:\s|$|<)))re";

// Doxygen's inline commands and Markdown's emphasis, in already escaped text.
std::string inlineCommands(std::string html) {
    struct Rule {
        std::regex pattern;
        std::string replacement;
    };
    static const std::vector<Rule> rules = [] {
        std::vector<Rule> r;
        auto add = [&r](const std::string& pattern, const std::string& replacement) {
            r.push_back({std::regex(pattern), replacement});
        };
        add(R"re(\\ref\s+\S+\s+"([^"]*)")re", "$1");
        add(R"(\\ref\s+)" + kWord, "$1");
        add(R"(\\(?:em|e|a)\s+)" + kWord, "<i>$1</i>");
        add(R"(\\b\s+)" + kWord, "<b>$1</b>");
        add(R"(\\(?:c|p)\s+)" + kWord, "<code>$1</code>");
        add(R"(\\f\$(.*?)\\f\$)", "<i>$1</i>");
        add(R"(\\note\b\s*)", "<b>Note:</b> ");
        add(R"(\\(?:sa|see)\b\s*)", "<b>See also:</b> ");
        add(R"(\\deprecated\b\s*)", "<b>Deprecated:</b> ");
        add(R"(\\warning\b\s*)", "<b>Warning:</b> ");
        add(R"(\\li\s+)", "<br>&bull; ");
        add(R"(\\(&lt;|&gt;|&amp;|[\\@$#%"]))", "$1");
        add(R"(\\[A-Za-z]+\s?)", "");
        // __bold__ and **bold**, not __INSTANCE_NAME__ or a name's own underscores.
        add(R"((^|[\s(])__([^_\s](?:[^_]*[a-z][^_]*)?)__(?=$|[\s.,;:!?)]))", "$1<b>$2</b>");
        add(R"(\*\*([^*\s](?:[^*]*[^*\s])?)\*\*)", "<b>$1</b>");
        add(R"((^|[\s(])\*([^*\s](?:[^*]*[^*\s])?)\*(?=$|[\s.,;:!?)]))", "$1<i>$2</i>");
        add(R"((^|[\s(])_([^_\s](?:[^_]*[^_\s])?)_(?=$|[\s.,;:!?)]))", "$1<i>$2</i>");
        return r;
    }();
    for (const Rule& rule : rules) html = std::regex_replace(html, rule.pattern, rule.replacement);
    return html;
}

// A paragraph's text as HTML: `code` spans as they are, the rest with its markup.
std::string inlineHtml(const std::string& text) {
    std::string html;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t open = text.find('`', at);
        const std::size_t close = open == std::string::npos ? std::string::npos : text.find('`', open + 1);
        if (close == std::string::npos) {
            html += inlineCommands(escapedKeepingTags(text.substr(at)));
            break;
        }
        html += inlineCommands(escapedKeepingTags(text.substr(at, open - at)));
        html += "<code>" + escaped(text.substr(open + 1, close - open - 1)) + "</code>";
        at = close + 1;
    }
    return html;
}

// The first word of a line that starts with a command: "section" for "\section id Title".
std::string commandOf(const std::string& line, std::string* rest) {
    if (line.size() < 2 || line[0] != '\\' || !std::isalpha(static_cast<unsigned char>(line[1]))) return {};
    std::size_t end = 1;
    while (end < line.size() && std::isalpha(static_cast<unsigned char>(line[end]))) ++end;
    *rest = trimmed(line.substr(end));
    return line.substr(1, end - 1);
}

// Lines without the indentation they have in common: a \code block's.
std::string dedented(const std::vector<std::string>& lines) {
    std::size_t common = std::string::npos;
    for (const std::string& line : lines) {
        const std::size_t indent = line.find_first_not_of(" \t");
        if (indent != std::string::npos) common = std::min(common, indent);
    }
    std::string text;
    for (const std::string& line : lines) {
        text += line.size() > common && common != std::string::npos ? line.substr(common) : trimmed(line);
        text += '\n';
    }
    while (!text.empty() && text.back() == '\n') text.pop_back();
    while (!text.empty() && text.front() == '\n') text.erase(0, 1);
    return text;
}

class Writer {
public:
    enum class List {
        None,
        Bullets,
        Ordered
    };
    std::string html;

    void text(const std::string& line) {
        if (m_list != List::None && !m_item.empty()) {
            m_item += ' ' + line;
        } else {
            if (!m_paragraph.empty()) m_paragraph += ' ';
            m_paragraph += line;
        }
    }
    void labelled(const std::string& label, const std::string& line) {
        endBlock();
        m_label = "<b>" + label + ":</b> ";
        m_paragraph = line;
    }
    void item(List list, const std::string& line) {
        flushParagraph();
        if (m_list != list) {
            endList();
            html += list == List::Ordered ? "<ol>" : "<ul>";
            m_list = list;
        }
        flushItem();
        m_item = line.empty() ? std::string(" ") : line;
    }
    void heading(const std::string& tag, const std::string& title) {
        endBlock();
        if (!title.empty()) html += "<" + tag + ">" + inlineHtml(title) + "</" + tag + ">";
    }
    void code(const std::vector<std::string>& lines) {
        endBlock();
        const std::string text = dedented(lines);
        if (!text.empty()) html += "<pre>" + escaped(text) + "</pre>";
    }
    void endBlock() {
        flushParagraph();
        endList();
    }

private:
    void flushParagraph() {
        const std::string text = trimmed(m_paragraph);
        // From the docs' own list tags on, a paragraph is a part of that list: the list
        // may go on over several paragraphs, and a <p> can't hold one.
        static const std::regex listTag(R"(</?(ul|ol|li)>)", std::regex::icase);
        std::smatch match;
        const std::size_t list = std::regex_search(text, match, listTag) ? std::size_t(match.position(0)) : text.size();
        const std::string before = trimmed(text.substr(0, list));
        if (!before.empty() || !m_label.empty()) html += "<p>" + m_label + inlineHtml(before) + "</p>";
        if (list < text.size()) html += inlineHtml(text.substr(list));
        m_paragraph.clear();
        m_label.clear();
    }
    void flushItem() {
        if (!m_item.empty()) html += "<li>" + inlineHtml(trimmed(m_item)) + "</li>";
        m_item.clear();
    }
    void endList() {
        flushItem();
        if (m_list != List::None) html += m_list == List::Ordered ? "</ol>" : "</ul>";
        m_list = List::None;
    }

    std::string m_paragraph;
    std::string m_label;
    std::string m_item;
    List m_list = List::None;
};

}  // namespace

std::string schemaDocHtml(const std::string& text) {
    static const std::regex bullet(R"(^[-*+]\s+(.*)$)");
    static const std::regex numbered(R"(^\d+[.)]\s+(.*)$)");
    Writer writer;
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find('\n', start);
        lines.push_back(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }

    bool inCode = false;
    bool skipping = false;  // a \todo, to the end of its paragraph
    std::vector<std::string> code;
    for (const std::string& raw : lines) {
        const std::string line = trimmed(raw);
        std::string rest;
        const std::string command = commandOf(line, &rest);
        if (inCode) {
            if (command == "endcode" || command == "endverbatim") {
                writer.code(code);
                code.clear();
                inCode = false;
            } else {
                code.push_back(raw);
            }
            continue;
        }
        if (line.empty()) {
            writer.endBlock();
            skipping = false;
            continue;
        }
        if (skipping) continue;
        std::smatch match;
        if (command == "code" || command == "verbatim") {
            writer.endBlock();
            inCode = true;
        } else if (command == "section" || command == "subsection" || command == "subsubsection") {
            // "\section id Title": the id is for links in USD's own docs.
            const std::size_t space = rest.find_first_of(" \t");
            writer.heading(command == "section" ? "h4" : "h5", space == std::string::npos ? std::string() : trimmed(rest.substr(space)));
        } else if (command == "par") {
            writer.heading("h5", rest);
        } else if (command == "anchor" || command == "image" || command == "snippet" || command == "dontinclude" ||
                   command == "include" || command == "htmlonly" || command == "endhtmlonly") {
            continue;
        } else if (command == "todo" || command == "internal") {
            writer.endBlock();
            skipping = true;
        } else if (command == "note" || command == "remark" || command == "remarks") {
            writer.labelled("Note", rest);
        } else if (command == "sa" || command == "see") {
            writer.labelled("See also", rest);
        } else if (command == "deprecated") {
            writer.labelled("Deprecated", rest);
        } else if (command == "warning" || command == "attention" || command == "important") {
            writer.labelled("Warning", rest);
        } else if (command == "li") {
            writer.item(Writer::List::Bullets, rest);
        } else if (std::regex_match(line, match, bullet)) {
            writer.item(Writer::List::Bullets, match[1].str());
        } else if (std::regex_match(line, match, numbered)) {
            writer.item(Writer::List::Ordered, match[1].str());
        } else {
            writer.text(line);
        }
    }
    if (inCode) writer.code(code);
    writer.endBlock();
    return writer.html;
}

}  // namespace usdcc::usd
