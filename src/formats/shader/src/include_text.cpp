#include <th/shader/shader.hpp>

#include <cctype>

// A light scan of HLSL text: enough to list the structs with their members,
// the functions with their parameters and the defines. Nothing is evaluated.
namespace th::shader {

namespace {

bool isIdentifierStart(char c)
{
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isIdentifierChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

/// The text without its comments; line breaks stay so defines keep their line.
std::string stripComments(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < text.size() && !(text[i] == '*' && text[i + 1] == '/')) {
                ++i;
            }
            i += 2;
            continue;
        }
        out.push_back(text[i]);
        ++i;
    }
    return out;
}

std::string trim(std::string_view text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

/// Collapses runs of whitespace into single spaces.
std::string squeeze(std::string_view text)
{
    std::string out;
    bool space = false;
    for (const char c : text) {
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            space = true;
            continue;
        }
        if (space && !out.empty()) {
            out.push_back(' ');
        }
        space = false;
        out.push_back(c);
    }
    return out;
}

/// "const float4 Color" -> ("float4", "Color"): the last word is the name,
/// the rest the type, qualifiers dropped.
std::pair<std::string, std::string> splitTypedName(std::string_view declaration)
{
    const std::string text = squeeze(trim(declaration));
    const size_t space = text.rfind(' ');
    if (space == std::string::npos) {
        return {"", text};
    }
    std::string type = text.substr(0, space);
    const std::string name = text.substr(space + 1);
    for (const std::string_view qualifier : {"const ", "in ", "out ", "inout ", "uniform "}) {
        if (type.rfind(qualifier, 0) == 0) {
            type.erase(0, qualifier.size());
        }
    }
    return {type, name};
}

std::vector<std::pair<std::string, std::string>> splitList(std::string_view body, char separator)
{
    std::vector<std::pair<std::string, std::string>> out;
    size_t start = 0;
    while (start <= body.size()) {
        size_t stop = body.find(separator, start);
        if (stop == std::string_view::npos) {
            stop = body.size();
        }
        const std::string item = trim(body.substr(start, stop - start));
        if (!item.empty()) {
            out.push_back(splitTypedName(item));
        }
        if (stop >= body.size()) {
            break;
        }
        start = stop + 1;
    }
    return out;
}

/// Position of the matching closer for the opener at `open`, or npos.
size_t matching(std::string_view text, size_t open, char opener, char closer)
{
    int depth = 0;
    for (size_t i = open; i < text.size(); ++i) {
        if (text[i] == opener) {
            ++depth;
        } else if (text[i] == closer) {
            --depth;
            if (depth == 0) {
                return i;
            }
        }
    }
    return std::string_view::npos;
}

} // namespace

const char* declarationKindName(Declaration::Kind kind)
{
    switch (kind) {
    case Declaration::Kind::Struct: return "struct";
    case Declaration::Kind::Function: return "function";
    case Declaration::Kind::Define: return "define";
    }
    return "?";
}

std::vector<Declaration> parseIncludeText(std::string_view source)
{
    std::vector<Declaration> out;
    const std::string text = stripComments(source);
    const std::string_view view(text);

    // the defines first, one per line
    for (size_t at = view.find("#define"); at != std::string_view::npos; at = view.find("#define", at + 7)) {
        size_t end = view.find('\n', at);
        if (end == std::string_view::npos) {
            end = view.size();
        }
        const std::string line = squeeze(view.substr(at + 7, end - at - 7));
        const size_t space = line.find(' ');
        Declaration define;
        define.kind = Declaration::Kind::Define;
        define.name = space == std::string::npos ? line : line.substr(0, space);
        define.value = space == std::string::npos ? std::string() : line.substr(space + 1);
        if (!define.name.empty()) {
            out.push_back(std::move(define));
        }
    }

    // structs and functions at the top level of the text
    size_t i = 0;
    while (i < view.size()) {
        const char c = view[i];
        if (c == '#') {
            // a preprocessor line was taken above
            const size_t end = view.find('\n', i);
            i = end == std::string_view::npos ? view.size() : end + 1;
            continue;
        }
        if (!isIdentifierStart(c)) {
            ++i;
            continue;
        }
        size_t wordEnd = i;
        while (wordEnd < view.size() && isIdentifierChar(view[wordEnd])) {
            ++wordEnd;
        }
        const std::string_view word = view.substr(i, wordEnd - i);
        if (word == "struct") {
            const size_t brace = view.find('{', wordEnd);
            if (brace == std::string_view::npos) {
                break;
            }
            const size_t close = matching(view, brace, '{', '}');
            if (close == std::string_view::npos) {
                break;
            }
            Declaration decl;
            decl.kind = Declaration::Kind::Struct;
            decl.name = trim(view.substr(wordEnd, brace - wordEnd));
            decl.members = splitList(view.substr(brace + 1, close - brace - 1), ';');
            out.push_back(std::move(decl));
            i = close + 1;
            continue;
        }
        // a function: <type> <name> ( <parameters> ) { ... }
        size_t j = wordEnd;
        while (j < view.size() && std::isspace(static_cast<unsigned char>(view[j])) != 0) {
            ++j;
        }
        if (j < view.size() && isIdentifierStart(view[j])) {
            size_t nameEnd = j;
            while (nameEnd < view.size() && isIdentifierChar(view[nameEnd])) {
                ++nameEnd;
            }
            size_t k = nameEnd;
            while (k < view.size() && std::isspace(static_cast<unsigned char>(view[k])) != 0) {
                ++k;
            }
            if (k < view.size() && view[k] == '(') {
                const size_t closeParen = matching(view, k, '(', ')');
                if (closeParen != std::string_view::npos) {
                    size_t b = closeParen + 1;
                    while (b < view.size() && std::isspace(static_cast<unsigned char>(view[b])) != 0) {
                        ++b;
                    }
                    if (b < view.size() && view[b] == '{') {
                        const size_t closeBrace = matching(view, b, '{', '}');
                        Declaration decl;
                        decl.kind = Declaration::Kind::Function;
                        decl.type = std::string(word);
                        decl.name = std::string(view.substr(j, nameEnd - j));
                        decl.members = splitList(view.substr(k + 1, closeParen - k - 1), ',');
                        out.push_back(std::move(decl));
                        i = closeBrace == std::string_view::npos ? view.size() : closeBrace + 1;
                        continue;
                    }
                }
            }
        }
        i = wordEnd;
    }
    return out;
}

} // namespace th::shader
