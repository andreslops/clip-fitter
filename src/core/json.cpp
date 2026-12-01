#include "core/json.h"

#include <cwctype>

#include "core/util.h"

namespace core {
namespace {

constexpr int kDeepest = 32;        // far more than anything read here; keeps the stack safe

class Parser {
public:
    explicit Parser(const std::wstring& text) : text_(text) {}

    bool Value(Json& out, int depth = 0) {
        if (depth > kDeepest) return false;
        Skip();
        if (at_ >= text_.size()) return false;
        if (text_[at_] == L'"') {
            out.kind = Json::Kind::String;
            return String(out.text);
        }
        if (Take(L'{')) return Object(out, depth);
        if (Take(L'[')) return Array(out, depth);
        return Literal(out);
    }

    bool AtEnd() {
        Skip();
        return at_ == text_.size();
    }

private:
    void Skip() {
        while (at_ < text_.size() && (iswspace(text_[at_]) || text_[at_] == 0xFEFF)) ++at_;
    }
    bool Take(wchar_t c) {
        Skip();
        if (at_ >= text_.size() || text_[at_] != c) return false;
        ++at_;
        return true;
    }
    bool Object(Json& out, int depth) {
        out.kind = Json::Kind::Object;
        if (Take(L'}')) return true;
        do {
            std::wstring name;
            Json value;
            Skip();
            if (!String(name) || !Take(L':') || !Value(value, depth + 1)) return false;
            out.members.emplace_back(std::move(name), std::move(value));
        } while (Take(L','));
        return Take(L'}');
    }
    bool Array(Json& out, int depth) {
        out.kind = Json::Kind::Array;
        if (Take(L']')) return true;
        do {
            Json value;
            if (!Value(value, depth + 1)) return false;
            out.items.push_back(std::move(value));
        } while (Take(L','));
        return Take(L']');
    }
    // A number, true, false or null.
    bool Literal(Json& out) {
        const size_t start = at_;
        while (at_ < text_.size() && (iswalnum(text_[at_]) || wcschr(L"+-.", text_[at_]))) ++at_;
        out.text = text_.substr(start, at_ - start);
        if (out.text == L"null") out.kind = Json::Kind::Null;
        else if (out.text == L"true" || out.text == L"false") out.kind = Json::Kind::Bool;
        else out.kind = Json::Kind::Number;
        return !out.text.empty();
    }
    bool String(std::wstring& out) {
        if (at_ >= text_.size() || text_[at_] != L'"') return false;
        ++at_;
        while (at_ < text_.size()) {
            wchar_t c = text_[at_++];
            if (c == L'"') return true;
            if (c != L'\\') {
                out += c;
                continue;
            }
            if (at_ >= text_.size()) return false;
            const wchar_t escape = text_[at_++];
            if (escape == L'u') {
                if (at_ + 4 > text_.size()) return false;
                out += (wchar_t)wcstoul(text_.substr(at_, 4).c_str(), nullptr, 16);
                at_ += 4;
            } else {
                out += escape == L'n' ? L'\n' : escape == L't' ? L'\t' : escape == L'r' ? L'\r' : escape;
            }
        }
        return false;
    }

    const std::wstring& text_;
    size_t at_ = 0;
};

}  // namespace

std::optional<Json> Json::Parse(const std::wstring& source) {
    Parser parser(source);
    Json value;
    if (!parser.Value(value) || !parser.AtEnd()) return std::nullopt;
    return value;
}

const Json* Json::Find(const wchar_t* name) const {
    for (const auto& member : members)
        if (member.first == name) return &member.second;
    return nullptr;
}

std::wstring Json::Text(const wchar_t* name) const {
    const Json* member = Find(name);
    return member && member->kind != Kind::Null ? member->text : std::wstring();
}

std::wstring JsonEscape(const std::wstring& text) {
    std::wstring result;
    for (wchar_t c : text) {
        if (c == L'"' || c == L'\\') result += L'\\';
        if (c < 0x20) result += Format(L"\\u%04x", c);
        else result += c;
    }
    return result;
}

}  // namespace core
